// Turns the pieces the person wants into an exact list of packets, each with its new time.
#pragma once

#include "media.h"

// Marks [start, end) of the source, as positions in its list of marks.
struct Piece {
    int start;
    int end;
    bool operator==(const Piece &) const = default;
};
using Pieces = std::vector<Piece>;

// What ffmpeg reads, one after another, to write the result. Times are ticks of the video.
struct Part {
    enum Kind {
        Source,  // the source, read at least from `from` to `to`
        Encoded, // the frames shown from `from` until `to`, encoded again
    };
    Kind kind;
    int64_t from;
    int64_t to;
    bool operator==(const Part &) const = default;
};

// The packets of one track with times in [from, to), copied with `shift` ticks added to them.
// `part` says where they are read from; the times in an encoded part begin at zero.
struct Run {
    int64_t from;
    int64_t to;
    int64_t shift;
    int part;
    bool operator==(const Run &) const = default;
};

struct Plan {
    // The first one is always the source: ffmpeg takes the description of each track from it.
    std::vector<Part> parts;
    std::vector<Run> video;
    std::vector<std::vector<Run>> audio;
};

// Throws a Problem if the pieces don't match the marks.
Plan makePlan(const Media &media, const std::vector<Cut> &cuts, const std::vector<Mark> &marks, const Pieces &pieces);

// The ffmpeg bitstream filter that keeps exactly `runs` and moves them to their new times. In what
// ffmpeg reads, the times of part i are offsets[i] ticks later than in the part itself.
QString packetFilter(const std::vector<Run> &runs, const std::vector<int64_t> &offsets);
