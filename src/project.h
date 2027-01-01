// One open video and the files made from it. Every change writes the real result to a hidden file
// beside the source: that file is what the player shows, and saving only gives it its name.
#pragma once

#include "source.h"

#include <QStringList>

class Project
{
public:
    // Reads the video. Throws a Problem if it can't be edited.
    explicit Project(const QString &path);
    // Removes what was not saved.
    ~Project();
    Project(const Project &) = delete;
    Project &operator=(const Project &) = delete;

    const Source source;

    // What to play: the last result, or the source while nothing has been changed.
    QString current() const { return m_result.isEmpty() ? source.path : m_result; }
    double playerStart() const { return m_playerStart; }

    // Writes the result of `pieces` and makes it the current one. If it fails nothing changes.
    void build(const Pieces &pieces);
    // Removes earlier results, which a player may have been using until now.
    void forgetOld();
    // Gives the current result its final name, beside the source, and returns it. A result that
    // already has one keeps it. Nothing is written again.
    QString save();

private:
    QString m_result;
    bool m_saved = false;
    double m_playerStart = 0;
    QStringList m_old;
};
