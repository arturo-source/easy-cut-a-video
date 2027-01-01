#include "media.h"

#include <algorithm>
#include <cmath>

int64_t Track::ticks(double seconds) const
{
    return std::llround(seconds * double(den) / double(num));
}

// Frames are stored in a different order than they are shown, so stopping after an arbitrary packet
// would leave holes. A position is clean only when everything before it is shown before everything
// after it. Keyframes that fail that (open GOPs) are never offered.
std::vector<Cut> cutsOf(const std::vector<Packet> &packets)
{
    const size_t n = packets.size();
    if (n == 0)
        return {};
    // earliest[i]: the first moment shown by any packet from i on.
    std::vector<int64_t> earliest(n, packets[n - 1].pts);
    for (size_t i = n - 1; i-- > 0;)
        earliest[i] = std::min(earliest[i + 1], packets[i].pts);

    std::vector<Cut> cuts{{packets[0].pts, true}};
    int64_t latest = packets[0].pts;
    int64_t end = latest + packets[0].duration;
    for (size_t i = 1; i < n; ++i) {
        if (latest < earliest[i])
            cuts.push_back({earliest[i], packets[i].key && packets[i].pts == earliest[i]});
        if (packets[i].pts > latest) {
            latest = packets[i].pts;
            end = latest + packets[i].duration;
        }
    }
    cuts.push_back({end, false});
    return cuts;
}

std::vector<Mark> marksOf(const std::vector<Packet> &packets, const std::vector<Cut> &cuts, bool exact)
{
    std::vector<Mark> marks;
    if (!exact) {
        for (const Cut &c : cuts)
            marks.push_back({c.tick, c.reset});
        return marks;
    }
    for (const Packet &p : packets) {
        if (p.pts >= cuts.front().tick)
            marks.push_back({p.pts, true});
    }
    std::ranges::sort(marks, {}, &Mark::tick);
    marks.erase(std::unique(marks.begin(), marks.end()), marks.end());
    marks.push_back({cuts.back().tick, false});
    return marks;
}

int64_t longestGap(const std::vector<Cut> &cuts)
{
    int64_t longest = 0;
    int64_t last = cuts.front().tick;
    for (size_t i = 0; i < cuts.size(); ++i) {
        if (cuts[i].reset || i + 1 == cuts.size()) {
            longest = std::max(longest, cuts[i].tick - last);
            last = cuts[i].tick;
        }
    }
    return longest;
}
