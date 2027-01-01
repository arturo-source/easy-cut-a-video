#include "plan.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace {

// A piece of video on both clocks: source ticks, and where it starts in the result.
struct Span {
    int64_t start;
    int64_t end;
    int64_t out;
    int part;
};

// Audio packets last about 21 ms and can't be split, so each piece of sound is a little longer or
// shorter than its piece of video. Copying each piece on its own adds those differences up, which
// is how lossless cutters drift. Here every piece is measured against the video's clock instead: it
// takes the packet closest to where the sound already written ends, and stops at the packet closest
// to where the picture ends. The error is at most half a packet however many cuts there are.
std::vector<Run> planAudio(const Track &video, const Track &track, const std::vector<Span> &spans)
{
    std::vector<Run> runs;
    const auto &ps = track.packets;
    // End of the sound written so far, in audio ticks of the result.
    std::optional<int64_t> written;
    for (const Span &s : spans) {
        const int64_t idealShift = track.ticks(video.seconds(s.out) - video.seconds(s.start));
        int64_t shift = idealShift;
        size_t first = 0;
        if (!written) {
            // One packet of lead-in before time zero, which decoders need and players skip.
            while (first + 1 < ps.size() && ps[first + 1].pts + ps[first + 1].duration + shift <= 0)
                ++first;
        } else {
            while (first < ps.size() && 2 * (ps[first].pts + idealShift) + ps[first].duration < 2 * *written)
                ++first;
            // Follow on with no gap, unless the source itself is silent here.
            if (first < ps.size() && ps[first].pts + idealShift - *written < ps[first].duration)
                shift = *written - ps[first].pts;
        }
        const int64_t stop = track.ticks(video.seconds(s.out + s.end - s.start));
        size_t last = first;
        while (last < ps.size() && 2 * (ps[last].pts + shift) + ps[last].duration <= 2 * stop)
            ++last;
        if (last > first) {
            runs.push_back({ps[first].pts, ps[last - 1].pts + 1, shift, s.part});
            written = ps[last - 1].pts + ps[last - 1].duration + shift;
        }
    }
    return runs;
}

} // namespace

// Each piece is copied from its first reset to its last clean cut. The few frames left at either
// side, if any, need others that are not there any more, so they are encoded again.
Plan makePlan(const Media &media, const std::vector<Cut> &cuts, const std::vector<Mark> &marks, const Pieces &pieces)
{
    const auto bad = [] { return Problem(QStringLiteral("That cut is not possible in this video.")); };
    if (pieces.empty())
        throw bad();

    Plan plan;
    std::vector<Span> spans;
    int64_t out = 0;
    for (const Piece &p : pieces) {
        if (p.start < 0 || p.start >= p.end || p.end >= int(marks.size()) || !marks[p.start].start)
            throw bad();
        const int64_t a = marks[p.start].tick;
        const int64_t b = marks[p.end].tick;

        auto cut = std::ranges::lower_bound(cuts, a, {}, &Cut::tick);
        while (cut != cuts.end() && !cut->reset)
            ++cut;
        int64_t resume = cut == cuts.end() ? b : std::min(cut->tick, b);
        int64_t stop = std::max(resume, std::prev(std::ranges::upper_bound(cuts, b, {}, &Cut::tick))->tick);
        if (resume == stop) // nothing to copy: the whole piece falls between two resets
            resume = stop = b;

        if (resume > a) {
            if (plan.parts.empty())
                plan.parts.push_back({Part::Source, a, a});
            plan.parts.push_back({Part::Encoded, a, resume});
            plan.video.push_back({0, resume - a, out, int(plan.parts.size()) - 1});
        }
        // Packets can only be dropped while reading, not reordered, so going back in the source
        // means reading it again. This part also gives the sound of the whole piece.
        if (resume == a && !plan.parts.empty() && plan.parts.back().kind == Part::Source && a >= plan.parts.back().to)
            plan.parts.back().to = b;
        else
            plan.parts.push_back({Part::Source, a, b});
        const int part = int(plan.parts.size()) - 1;
        if (stop > resume)
            plan.video.push_back({resume, stop, out - a, part});
        if (b > stop) {
            plan.parts.push_back({Part::Encoded, stop, b});
            plan.video.push_back({0, b - stop, out + stop - a, int(plan.parts.size()) - 1});
        }
        spans.push_back({a, b, out, part});
        out += b - a;
    }
    for (const Track &t : media.audio)
        plan.audio.push_back(planAudio(media.video, t, spans));
    return plan;
}

QString packetFilter(const std::vector<Run> &runs, const std::vector<int64_t> &offsets)
{
    QString keep = QStringLiteral("0");
    QString moved;
    int64_t before = 0;
    for (const Run &r : runs) {
        const int64_t offset = offsets[r.part];
        keep += QStringLiteral("+between(pts,%1,%2)").arg(r.from + offset).arg(r.to + offset - 1);
        const int64_t delta = r.shift - offset;
        moved += QStringLiteral("+gte(PTS,%1)*(%2)").arg(r.from + offset).arg(delta - before);
        before = delta;
    }
    // Decoding times only have to go up, also where two parts meet.
    return QStringLiteral("noise=drop='not(%1)',setts=pts='PTS%2':dts='max(DTS%2,PREV_OUTDTS+1)'").arg(keep, moved);
}
