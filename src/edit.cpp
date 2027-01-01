#include "edit.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double tiny = 1e-6;

// Parts that continue each other in the source become one piece again, so nothing is cut there.
void append(Pieces &pieces, const Piece &p)
{
    if (!pieces.empty() && pieces.back().end == p.start)
        pieces.back().end = p.end;
    else
        pieces.push_back(p);
}

} // namespace

Edit::Edit(const Source &source, Pieces pieces)
    : m_source(&source)
    , m_pieces(std::move(pieces))
{
    for (int i = 0; i < int(m_pieces.size()); ++i) {
        const Piece &p = m_pieces[i];
        m_starts.push_back(m_total);
        const double shift = m_total - source.times[p.start];
        for (int mark = p.start; mark < p.end; ++mark)
            m_bounds.push_back({source.times[mark] + shift, i, mark, source.marks[mark].start});
        m_total = source.times[p.end] + shift;
    }
    // At the end nothing has to begin, so it can take the place of a start.
    m_bounds.push_back({m_total, int(m_pieces.size()), -1, true});
    for (int i = 0; i < int(m_bounds.size()); ++i) {
        if (m_bounds[i].start)
            m_startBounds.push_back(i);
    }
}

std::vector<double> Edit::joins() const
{
    return m_starts.empty() ? m_starts : std::vector<double>(m_starts.begin() + 1, m_starts.end());
}

int Edit::nearest(double time) const
{
    const auto after = std::ranges::lower_bound(m_bounds, time, {}, &Bound::time);
    const int i = int(std::min<ptrdiff_t>(after - m_bounds.begin(), ptrdiff_t(m_bounds.size()) - 1));
    return i > 0 && time - m_bounds[i - 1].time < m_bounds[i].time - time ? i - 1 : i;
}

int Edit::nearestStart(double time) const
{
    const auto after = std::ranges::lower_bound(m_startBounds, time, {}, [this](int b) { return m_bounds[b].time; });
    if (after == m_startBounds.end())
        return m_startBounds.back();
    if (after == m_startBounds.begin())
        return *after;
    const int before = *(after - 1);
    return time - m_bounds[before].time < m_bounds[*after].time - time ? before : *after;
}

int Edit::step(int bound, int steps, bool onlyStarts) const
{
    if (!onlyStarts)
        return std::clamp(bound + steps, 0, int(m_bounds.size()) - 1);
    const auto at = std::ranges::lower_bound(m_startBounds, bound) - m_startBounds.begin();
    return m_startBounds[std::clamp<ptrdiff_t>(at + steps, 0, ptrdiff_t(m_startBounds.size()) - 1)];
}

// The pieces split at `bounds`, each part with the time where it starts.
std::vector<Edit::Placed> Edit::splitAt(std::vector<int> bounds) const
{
    std::ranges::sort(bounds);
    std::vector<Placed> parts;
    for (int i = 0; i < int(m_pieces.size()); ++i) {
        Piece rest = m_pieces[i];
        double time = m_starts[i];
        for (int b : bounds) {
            const Bound &cut = m_bounds[b];
            if (cut.piece != i || cut.mark <= rest.start)
                continue;
            parts.push_back({{rest.start, cut.mark}, time});
            rest.start = cut.mark;
            time = cut.time;
        }
        parts.push_back({rest, time});
    }
    return parts;
}

Pieces Edit::removed(int from, int to) const
{
    Pieces kept;
    for (const Placed &p : splitAt({from, to})) {
        if (p.time < m_bounds[from].time - tiny || p.time > m_bounds[to].time - tiny)
            append(kept, p.piece);
    }
    return kept;
}

Pieces Edit::moved(int from, int to, int target) const
{
    const double a = m_bounds[from].time;
    const double b = m_bounds[to].time;
    const double at = m_bounds[target].time;
    Pieces before, moving, after;
    for (const Placed &p : splitAt({from, to, target})) {
        const bool inside = p.time > a - tiny && p.time < b - tiny;
        (inside ? moving : p.time < at - tiny ? before : after).push_back(p.piece);
    }
    Pieces all;
    for (const Pieces *group : {&before, &moving, &after}) {
        for (const Piece &p : *group)
            append(all, p);
    }
    return all;
}

int Edit::pieceAt(double time) const
{
    const auto after = std::ranges::upper_bound(m_starts, time + tiny);
    return std::max(0, int(after - m_starts.begin()) - 1);
}

double Edit::frame(double time, int step) const
{
    // A player's clock and ours can differ by a rounding of the file's ticks.
    constexpr double slack = 0.002;
    const std::vector<double> &frames = m_source->frames;
    int i = pieceAt(time + slack);
    const auto range = [&](int piece) {
        const auto index = [&](int mark) { return std::ranges::lower_bound(frames, m_source->times[mark] - tiny) - frames.begin(); };
        return std::pair(index(m_pieces[piece].start), index(m_pieces[piece].end) - 1);
    };
    auto [first, last] = range(i);
    const double inSource = time + slack - m_starts[i] + m_source->times[m_pieces[i].start];
    auto at = std::clamp(std::ranges::upper_bound(frames, inSource) - frames.begin() - 1, first, last) + step;
    if (at < first) {
        if (i == 0)
            return 0;
        --i;
        at = range(i).second;
    } else if (at > last) {
        if (i + 1 == int(m_pieces.size()))
            at = last;
        else
            at = range(++i).first;
    }
    return m_starts[i] + frames[at] - m_source->times[m_pieces[i].start];
}

double Edit::loudness(double from, double to) const
{
    const QByteArray &peaks = m_source->peaks;
    int top = 0;
    for (int i = pieceAt(from); i < int(m_pieces.size()) && m_starts[i] < to; ++i) {
        const double end = i + 1 < int(m_starts.size()) ? m_starts[i + 1] : m_total;
        const double shift = m_source->times[m_pieces[i].start] - m_starts[i] - m_source->peaksStart;
        const auto first = std::max<qsizetype>(0, qsizetype(std::floor((std::max(from, m_starts[i]) + shift) * peaksPerSecond)));
        const auto last = std::min(peaks.size(), std::max(first + 1, qsizetype(std::ceil((std::min(to, end) + shift) * peaksPerSecond))));
        for (qsizetype p = first; p < last; ++p)
            top = std::max(top, int(quint8(peaks[p])));
    }
    return std::sqrt(top / 255.0);
}
