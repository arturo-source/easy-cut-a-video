// Everything that runs ffmpeg: reading a file, writing the result, and checking it.
// These functions take seconds, so they are called away from the window's thread.
#pragma once

#include "plan.h"

#include <QByteArray>

struct Source {
    QString path;
    Media media;
    std::vector<Cut> cuts;
    std::vector<Mark> marks;
    // Whether any frame can be an edge, encoding again only the few frames around it.
    bool exact = false;
    // When each frame appears, in seconds from the first one, in order.
    std::vector<double> frames;
    // The same for each mark.
    std::vector<double> times;
    // Loudness from 0 to 255, peaksPerSecond of them per second.
    QByteArray peaks;
    // When the first peak sounds, in seconds from the first frame.
    double peaksStart = 0;
    // What a player's clock says when the first frame appears.
    double playerStart = 0;
};

constexpr int peaksPerSecond = 100;

Source openSource(const QString &path);

// Writes `pieces` of `source` to `out`, copying packets as they are and encoding only the frames
// around a cut that can't be copied. Then it reads the new file back to check that it holds exactly
// the planned packets at exactly the planned times. Returns the result's playerStart.
double writeResult(const Source &source, const Pieces &pieces, const QString &out);

// Makes every running and future ffmpeg stop, to close the app without waiting.
void stopWorking();
