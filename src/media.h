// What a video file holds: its tracks, every packet in them, and where it can be cut.
#pragma once

#include <QString>
#include <cstdint>
#include <stdexcept>
#include <vector>

// Something went wrong, in words for the person using the app.
struct Problem : std::runtime_error {
    explicit Problem(const QString &message) : std::runtime_error(message.toStdString()) {}
    QString message() const { return QString::fromUtf8(what()); }
};

// One compressed packet, with times in ticks of its track's time base.
struct Packet {
    int64_t pts = 0;
    int64_t duration = 0;
    int64_t size = 0;
    bool key = false;
};

struct Track {
    int index = 0;
    QString codec;
    QString pixelFormat;
    // Seconds per tick, as num / den.
    int64_t num = 1;
    int64_t den = 1;
    std::vector<Packet> packets; // in file (decoding) order

    double seconds(int64_t ticks) const { return double(ticks) * double(num) / double(den); }
    int64_t ticks(double seconds) const;
};

// How the picture was encoded, so that new frames can be made to match.
struct Encoding {
    QString profile;
    int level = 0;
    int reorder = 0; // frames a player holds back to put them in order
    bool interlaced = false;
};

struct Media {
    Track video;
    std::vector<Track> audio;
    Encoding encoding;
    // The file's own start time in seconds, which ffmpeg and players subtract.
    double startTime = 0;
};

// A place where the packets can be split and still play. `tick` is the moment on screen. Every cut
// can end a copy; only a `reset`, a keyframe that needs nothing before it, can start one.
struct Cut {
    int64_t tick;
    bool reset;
    bool operator==(const Cut &) const = default;
};

// A place the person can choose as an edge: the moment a frame appears. Every mark can end a piece;
// only a `start` mark can begin one.
struct Mark {
    int64_t tick;
    bool start;
    bool operator==(const Mark &) const = default;
};

std::vector<Cut> cutsOf(const std::vector<Packet> &packets);
// Every frame if the frames around a cut can be encoded (`exact`), or else only the clean cuts.
std::vector<Mark> marksOf(const std::vector<Packet> &packets, const std::vector<Cut> &cuts, bool exact);
// The longest time between two resets, in ticks.
int64_t longestGap(const std::vector<Cut> &cuts);
