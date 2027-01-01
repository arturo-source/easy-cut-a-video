#include "mp4.h"

#include <QFile>
#include <QtEndian>
#include <optional>
#include <vector>

namespace {

struct BadMp4 {};

// Where a box is, its 8-byte header included.
struct Place {
    qint64 at;
    qint64 size;
};

// The moov box, which describes the whole file, and the path of boxes down to avcC in it.
struct Index {
    qint64 at = 0;
    QByteArray bytes;
    std::vector<Place> path;
};

// Parameter sets as they are stored: how many, and their bytes.
struct Sets {
    int spsCount;
    QByteArray sps;
    int ppsCount;
    QByteArray pps;
    QByteArray rest;
};

quint64 number(const QByteArray &b, qint64 at, int length)
{
    if (at < 0 || at + length > b.size())
        throw BadMp4{};
    quint64 n = 0;
    for (int i = 0; i < length; ++i)
        n = n << 8 | quint8(b[at + i]);
    return n;
}

constexpr quint64 name(const char (&s)[5])
{
    return quint64(s[0]) << 24 | quint64(s[1]) << 16 | quint64(s[2]) << 8 | quint64(s[3]);
}

// The boxes to go through, and how many bytes come before the boxes inside each one.
constexpr struct {
    quint64 name;
    int skip;
} steps[] = {{name("moov"), 8}, {name("trak"), 8}, {name("mdia"), 8}, {name("minf"), 8}, {name("stbl"), 8}, {name("stsd"), 16}, {name("avc1"), 86}, {name("avcC"), 8}};

// Tracks without avc1, such as sound, are passed over.
bool find(const QByteArray &b, qint64 from, qint64 to, size_t depth, std::vector<Place> &path)
{
    for (qint64 at = from; at + 8 <= to;) {
        const qint64 size = qint64(number(b, at, 4));
        if (size < 8 || size > to - at)
            return false;
        if (number(b, at + 4, 4) == steps[depth].name) {
            path.push_back({at, size});
            if (depth + 1 == std::size(steps) || find(b, at + steps[depth].skip, at + size, depth + 1, path))
                return true;
            path.resize(depth);
        }
        at += size;
    }
    return false;
}

Index readIndex(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw BadMp4{};
    for (qint64 at = 0; at + 16 <= file.size();) {
        file.seek(at);
        const QByteArray head = file.read(16);
        qint64 size = qint64(number(head, 0, 4));
        if (size == 1)
            size = qint64(number(head, 8, 8));
        else if (size == 0)
            size = file.size() - at;
        if (size < 8 || size > file.size() - at)
            throw BadMp4{};
        if (number(head, 4, 4) == steps[0].name) {
            file.seek(at);
            Index index{at, file.read(size), {}};
            if (!find(index.bytes, 0, index.bytes.size(), 0, index.path))
                throw BadMp4{};
            return index;
        }
        at += size;
    }
    throw BadMp4{};
}

QByteArray settingsOf(const Index &index)
{
    const Place box = index.path.back();
    return index.bytes.mid(box.at + 8, box.size - 8);
}

Sets setsOf(const QByteArray &c)
{
    const int spsCount = int(number(c, 5, 1) & 31);
    qint64 at = 6;
    for (int i = 0; i < spsCount; ++i)
        at += 2 + qint64(number(c, at, 2));
    const int ppsCount = int(number(c, at, 1));
    qint64 end = at + 1;
    for (int i = 0; i < ppsCount; ++i)
        end += 2 + qint64(number(c, end, 2));
    if (end > c.size())
        throw BadMp4{};
    return {spsCount, c.mid(6, at - 6), ppsCount, c.mid(at + 1, end - at - 1), c.mid(end)};
}

} // namespace

bool canMixSettings(const QString &path)
{
    try {
        const QByteArray c = settingsOf(readIndex(path));
        const Sets sets = setsOf(c);
        // ffmpeg writes 4-byte lengths before each frame, so the source has to use them too. Few
        // settings means low numbers, well away from ownSettings.
        return (c[4] & 3) == 3 && sets.spsCount == 1 && sets.ppsCount < ownSettings;
    } catch (BadMp4) {
        return false;
    }
}

bool addSettings(const QString &path, const QStringList &others)
{
    try {
        Index index = readIndex(path);
        const QByteArray old = settingsOf(index);
        const QByteArray first = settingsOf(readIndex(others.first()));
        for (const QString &o : others) {
            if (settingsOf(readIndex(o)) != first)
                return false;
        }
        const Sets mine = setsOf(old);
        const Sets more = setsOf(first);
        const QByteArray fresh = old.left(5) + char(0xe0 | (mine.spsCount + more.spsCount)) + mine.sps + more.sps
            + char(mine.ppsCount + more.ppsCount) + mine.pps + more.pps + mine.rest;

        QFile file(path);
        // The box can only grow in place at the end of the file, which is where ffmpeg leaves it.
        if (!file.open(QIODevice::ReadWrite) || index.at + index.bytes.size() != file.size())
            return false;
        index.bytes.replace(index.path.back().at + 8, old.size(), fresh);
        for (const Place &p : index.path)
            qToBigEndian(quint32(p.size + fresh.size() - old.size()), index.bytes.data() + p.at);
        return file.seek(index.at) && file.write(index.bytes) == index.bytes.size() && file.flush();
    } catch (BadMp4) {
        return false;
    }
}
