// The one thing ffmpeg can't do when joining: let one H.264 track hold frames from two encoders.
//
// Every H.264 frame names the settings it was encoded with (its "parameter sets"), and an MP4 lists
// those sets once, in a box called avcC. ffmpeg keeps only the source's list, so the frames encoded
// around a cut would have no settings. This adds theirs to the list.
#pragma once

#include <QStringList>

// The number of the settings used for the frames encoded here. Sources use 0 or close to it.
constexpr int ownSettings = 7;

// Whether frames encoded here can live in the same track as those of `path`.
bool canMixSettings(const QString &path);

// Adds the settings of `others`, which must all be the same, to those of the finished file `path`.
// Returns false, leaving the file alone, if they aren't laid out as expected.
bool addSettings(const QString &path, const QStringList &others);
