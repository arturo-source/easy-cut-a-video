#include "source.h"

#include "mp4.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QtEndian>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>

using namespace Qt::StringLiterals;

namespace {

constexpr int waveRate = 8000;
// The most seconds encoded at one side of a cut. Files with rarer resets keep to their clean cuts.
constexpr double longestEncoded = 30;
// Seconds read before and after the packets wanted, since sound and picture aren't stored in step.
constexpr double margin = 5;
// How many ffmpeg run at the same time.
constexpr size_t together = 4;

std::atomic<bool> stopping = false;

// ffmpeg comes with the app. When it doesn't, it is looked for in the system, and also where
// Homebrew puts it, which apps opened from the macOS Finder are not told about.
QString programPath(const QString &name)
{
    const QString own = QStandardPaths::findExecutable(name, {QCoreApplication::applicationDirPath()});
    if (!own.isEmpty())
        return own;
    const QString system = QStandardPaths::findExecutable(name);
    return system.isEmpty() ? QStandardPaths::findExecutable(name, {u"/opt/homebrew/bin"_s, u"/usr/local/bin"_s}) : system;
}

// Runs a program and returns what it printed.
QByteArray run(const QString &program, const QStringList &args)
{
    const QString path = programPath(program);
    if (path.isEmpty())
        throw Problem(u"%1 is missing. Install ffmpeg 5.1 or later."_s.arg(program));
    QProcess process;
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(path, args);
    while (!process.waitForFinished(100)) {
        if (process.error() == QProcess::FailedToStart)
            throw Problem(u"Could not run %1: %2"_s.arg(path, process.errorString()));
        if (stopping) {
            process.kill();
            process.waitForFinished();
            throw Problem(u"Stopped."_s);
        }
        if (process.state() == QProcess::NotRunning)
            break;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const QStringList lines = QString::fromLocal8Bit(process.readAllStandardError()).trimmed().split(u'\n');
        throw Problem(u"%1 failed: %2"_s.arg(program, lines.mid(std::max<qsizetype>(0, lines.size() - 3)).join(u" · "_s)));
    }
    return process.readAllStandardOutput();
}

// Runs `program` once per list of arguments, a few at the same time.
std::vector<QByteArray> runTogether(const QString &program, const std::vector<QStringList> &all)
{
    std::vector<QByteArray> printed(all.size());
    std::atomic<size_t> next = 0;
    const auto work = [&] {
        for (size_t i; (i = next++) < all.size();)
            printed[i] = run(program, all[i]);
    };
    std::vector<std::future<void>> workers;
    for (size_t i = 0; i < std::min(together, all.size()); ++i)
        workers.push_back(std::async(std::launch::async, work));
    for (auto &w : workers)
        w.wait(); // all of them use the variables above, so none can be left behind
    for (auto &w : workers)
        w.get();
    return printed;
}

template<typename F>
void eachLine(const QByteArray &text, F use)
{
    for (qsizetype at = 0; at < text.size();) {
        qsizetype end = text.indexOf('\n', at);
        if (end < 0)
            end = text.size();
        use(QByteArray::fromRawData(text.constData() + at, end - at).trimmed());
        at = end + 1;
    }
}

// Some containers leave packets without a duration. They get the track's average.
void fillDurations(Track &t)
{
    if (t.packets.size() < 2)
        return;
    const auto [lo, hi] = std::ranges::minmax(t.packets, {}, &Packet::pts);
    const int64_t average = (hi.pts - lo.pts) / int64_t(t.packets.size() - 1);
    for (Packet &p : t.packets) {
        if (p.duration <= 0)
            p.duration = average;
    }
}

// Reads the tracks and every packet of `path`. Nothing is decoded.
Media readMedia(const QString &path)
{
    const auto said = runTogether(u"ffprobe"_s, {
        {u"-v"_s, u"error"_s, u"-show_entries"_s, u"format=start_time:stream=index,codec_type,codec_name,pix_fmt,profile,level,has_b_frames,field_order,time_base:stream_disposition=attached_pic"_s, u"-of"_s, u"json"_s, path},
        {u"-v"_s, u"error"_s, u"-show_entries"_s, u"packet=stream_index,pts,duration,size,flags"_s, u"-of"_s, u"csv=p=0"_s, path},
    });
    const QJsonObject probe = QJsonDocument::fromJson(said[0]).object();

    Media media;
    media.startTime = probe[u"format"_s][u"start_time"_s].toString().toDouble();
    bool hasVideo = false;
    for (const QJsonValue &s : probe[u"streams"_s].toArray()) {
        const QString type = s[u"codec_type"_s].toString();
        const bool picture = type == u"video" && !hasVideo && s[u"disposition"_s][u"attached_pic"_s].toInt() == 0;
        if (!picture && type != u"audio")
            continue;
        Track track;
        track.index = s[u"index"_s].toInt();
        track.codec = s[u"codec_name"_s].toString();
        track.pixelFormat = s[u"pix_fmt"_s].toString();
        const QStringList base = s[u"time_base"_s].toString().split(u'/');
        track.num = std::max(1LL, base.value(0).toLongLong());
        track.den = std::max(1LL, base.value(1).toLongLong());
        if (!picture) {
            media.audio.push_back(track);
            continue;
        }
        hasVideo = true;
        media.video = track;
        const QString order = s[u"field_order"_s].toString(u"unknown"_s);
        media.encoding = {s[u"profile"_s].toString(), s[u"level"_s].toInt(), s[u"has_b_frames"_s].toInt(), order != u"progressive" && order != u"unknown"};
    }
    if (!hasVideo)
        throw Problem(u"This file has no picture. Is it really a video?"_s);

    eachLine(said[1], [&](const QByteArray &line) {
        const QList<QByteArray> f = line.split(',');
        if (f.size() < 5)
            return;
        const int index = f[0].toInt();
        Track *track = index == media.video.index ? &media.video : nullptr;
        for (Track &a : media.audio) {
            if (a.index == index)
                track = &a;
        }
        if (!track)
            return;
        bool ok = false;
        const int64_t pts = f[1].toLongLong(&ok);
        if (!ok)
            throw Problem(u"This video has missing timestamps, so it can't be cut precisely. Ask for an MP4 export."_s);
        track->packets.push_back({pts, f[2].toLongLong(), f[3].toLongLong(), f[4].startsWith('K')});
    });
    if (media.video.packets.empty())
        throw Problem(u"This file has no picture. Is it really a video?"_s);
    fillDurations(media.video);
    for (Track &a : media.audio)
        fillDurations(a);
    return media;
}

// H.264 and HEVC files also mark as keyframes some frames that don't reset the decoder (open GOPs).
// Starting a copy there shows wrong or misordered frames after the join. These are the types of the
// frames that do (IDR and BLA), or nothing for codecs where every keyframe does.
QString resetTypes(const QString &codec)
{
    return codec == u"h264" ? u"5"_s : codec == u"hevc" ? u"16-20"_s : QString();
}

// Unmarks every keyframe whose time isn't in `table`, ffmpeg's list of the true resets.
void keepResets(Track &video, const QByteArray &table)
{
    QSet<qint64> resets;
    eachLine(table, [&](const QByteArray &line) {
        const QList<QByteArray> f = line.split(',');
        if (!line.startsWith('#') && f.size() >= 6)
            resets.insert(f[2].trimmed().toLongLong());
    });
    for (Packet &p : video.packets)
        p.key = p.key && resets.contains(p.pts);
}

QByteArray peaksOf(const QByteArray &pcm)
{
    constexpr int perPeak = waveRate / peaksPerSecond;
    const auto *bytes = reinterpret_cast<const uchar *>(pcm.constData());
    const qsizetype samples = pcm.size() / 2;
    QByteArray peaks;
    peaks.reserve(samples / perPeak + 1);
    for (qsizetype at = 0; at < samples; at += perPeak) {
        int top = 0;
        for (qsizetype i = at; i < std::min(samples, at + perPeak); ++i)
            top = std::max(top, std::abs(int(qFromLittleEndian<qint16>(bytes + 2 * i))));
        peaks.append(char(std::min(255, top / 128)));
    }
    return peaks;
}

QString x264Profile(const Encoding &e)
{
    if (e.profile == u"Constrained Baseline" || e.profile == u"Baseline")
        return u"baseline"_s;
    if (e.profile == u"Main")
        return u"main"_s;
    return e.profile == u"High" ? u"high"_s : QString();
}

bool isMp4(const QString &path)
{
    return QStringList{u"mp4"_s, u"mov"_s, u"m4v"_s}.contains(QFileInfo(path).suffix().toLower());
}

// Whether frames can be encoded to look like the rest of the track. ffmpeg joins files track by
// track, so the picture also has to come first.
bool canMatch(const Media &m)
{
    const Track &v = m.video;
    return v.codec == u"h264" && v.index == 0 && (v.pixelFormat == u"yuv420p" || v.pixelFormat == u"yuvj420p") && !m.encoding.interlaced && v.num == 1
        && !x264Profile(m.encoding).isEmpty();
}

double playerStart(const Media &m, int64_t firstFrame)
{
    return m.video.seconds(firstFrame) - m.startTime;
}

QString encodedPath(const QString &out, size_t part) { return u"%1-%2.mp4"_s.arg(out).arg(part); }

// Encodes the frames shown from `from` until `to` with the source's own profile, level and frame
// order, so that players don't notice where they join. Their times start at zero.
QStringList encodeArgs(const Source &s, const Part &part, const QString &out)
{
    const Track &v = s.media.video;
    const Encoding &e = s.media.encoding;
    QStringList args{u"-v"_s, u"error"_s, u"-y"_s, u"-copyts"_s, u"-noautorotate"_s};
    // Decoding has to begin at a reset.
    int64_t reset = s.cuts.front().tick;
    for (const Cut &c : s.cuts) {
        if (c.tick > part.from)
            break;
        if (c.reset)
            reset = c.tick;
    }
    const double jump = v.seconds(reset) - s.media.startTime - 0.05;
    if (jump > 0)
        args << u"-ss"_s << u"%1ms"_s.arg(int64_t(jump * 1000));

    const QString profile = x264Profile(e);
    QString tuning = u"sps-id=%1:stitchable=1:open-gop=0"_s.arg(ownSettings);
    tuning += e.reorder == 0 || profile == u"baseline" ? u":bframes=0"_s : e.reorder == 1 ? u":bframes=2:b-pyramid=none"_s : u":bframes=3:b-pyramid=normal"_s;
    if (e.level >= 10)
        tuning += u":level=%1"_s.arg(e.level);
    return args << u"-i"_s << s.path << u"-map"_s << u"0:0"_s
                << u"-vf"_s << u"trim=start_pts=%1:end_pts=%2,setpts=PTS-%1"_s.arg(part.from).arg(part.to)
                << u"-fps_mode"_s << u"passthrough"_s << u"-enc_time_base"_s << u"1:%1"_s.arg(v.den) << u"-video_track_timescale"_s << QString::number(v.den)
                << u"-c:v"_s << u"libx264"_s << u"-preset"_s << u"medium"_s << u"-crf"_s << u"16"_s << u"-g"_s << u"9999"_s
                << u"-pix_fmt"_s << v.pixelFormat << u"-profile:v"_s << profile << u"-x264-params"_s << tuning
                << u"-map_metadata"_s << u"-1"_s << out;
}

// Where the parts are on the clock of what ffmpeg reads.
struct Layout {
    int64_t spacing;             // seconds between the start of two parts
    std::vector<double> origins; // the second of each part that ffmpeg takes as its zero

    std::vector<int64_t> offsets(const Track &t) const
    {
        std::vector<int64_t> all;
        for (size_t i = 0; i < origins.size(); ++i)
            all.push_back(int64_t(i) * spacing * t.den / t.num - t.ticks(origins[i]));
        return all;
    }
};

// Writes the list of parts for ffmpeg's joiner.
Layout writeList(const Source &s, const Plan &plan, const QString &out, const QString &list)
{
    // Whole seconds that are also whole ticks of every track.
    int64_t unit = s.media.video.num;
    double length = s.media.video.seconds(s.cuts.back().tick);
    for (const Track &a : s.media.audio) {
        unit *= a.num;
        if (!a.packets.empty())
            length = std::max(length, a.seconds(a.packets.back().pts));
    }
    const auto quoted = [](QString path) { return path.replace(u"'"_s, u"'\\''"_s); };

    Layout layout{(int64_t(length + 10) / unit + 1) * unit, {}};
    QString text = u"ffconcat version 1.0\n"_s;
    for (size_t i = 0; i < plan.parts.size(); ++i) {
        const Part &p = plan.parts[i];
        if (p.kind == Part::Encoded) {
            text += u"file '%1'\n"_s.arg(quoted(encodedPath(out, i)));
            layout.origins.push_back(0);
        } else {
            text += u"file '%1'\n"_s.arg(quoted(s.path));
            double origin = s.media.startTime;
            // Other containers may have no index to jump with, so they are read whole.
            if (isMp4(s.path)) {
                const int64_t jump = int64_t(s.media.video.seconds(p.from) - margin) / unit * unit;
                if (jump > 0) {
                    text += u"inpoint %1\n"_s.arg(jump);
                    origin = double(jump);
                }
                text += u"outpoint %1\n"_s.arg(int64_t(s.media.video.seconds(p.to) + margin) + 1);
            }
            layout.origins.push_back(origin);
        }
        text += u"duration %1\n"_s.arg(layout.spacing);
    }
    QFile file(list);
    if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0)
        throw Problem(u"Could not write to the folder of the video. Check its permissions and free space."_s);
    return layout;
}

Problem mismatch()
{
    return Problem(u"The new video did not match what you asked for, so it was discarded. The original is untouched."_s);
}

// The packets `runs` should give, with their new times.
std::vector<Packet> plannedPackets(const Track &track, const Plan &plan, const std::vector<Run> &runs, const QString &out)
{
    std::vector<Packet> wanted;
    const auto add = [&](const Packet &p, int64_t shift) {
        wanted.push_back(p);
        wanted.back().pts += shift;
    };
    for (const Run &r : runs) {
        const Part &part = plan.parts[r.part];
        if (part.kind == Part::Source) {
            for (const Packet &p : track.packets) {
                if (p.pts >= r.from && p.pts < r.to)
                    add(p, r.shift);
            }
            continue;
        }
        // One frame for each one of the source, at the same moment.
        const Track made = readMedia(encodedPath(out, size_t(r.part))).video;
        std::vector<int64_t> times, others;
        for (const Packet &p : track.packets) {
            if (p.pts >= part.from && p.pts < part.to)
                times.push_back(p.pts - part.from);
        }
        for (const Packet &p : made.packets) {
            others.push_back(p.pts);
            add(p, r.shift);
        }
        std::ranges::sort(times);
        std::ranges::sort(others);
        if (times != others || made.den != track.den || made.num != track.num)
            throw mismatch();
    }
    return wanted;
}

void checkPackets(const Track &source, const std::vector<Packet> &wanted, const Track &got, double base)
{
    if (got.packets.size() != wanted.size())
        throw mismatch();
    // ffmpeg before version 6 writes Opus to Matroska 6.5 ms early, its lead-in, always the same.
    const double most = source.codec == u"opus" ? 0.008 : 0.002;
    for (size_t i = 0; i < wanted.size(); ++i) {
        const double late = got.seconds(got.packets[i].pts) - source.seconds(wanted[i].pts) - base;
        if (got.packets[i].size != wanted[i].size || std::abs(late) > most)
            throw mismatch();
    }
}

} // namespace

void stopWorking() { stopping = true; }

Source openSource(const QString &path)
{
    Source s;
    s.path = path;
    s.media = readMedia(path);
    Track &video = s.media.video;
    const bool hasSound = !s.media.audio.empty() && !s.media.audio[0].packets.empty();
    const QString resets = resetTypes(video.codec);

    // These take nearly all the time of opening a video, so they skip what they don't need.
    std::vector<QStringList> jobs;
    if (!resets.isEmpty())
        jobs.push_back({u"-v"_s, u"error"_s, u"-copyts"_s, u"-i"_s, path, u"-map"_s, u"0:%1"_s.arg(video.index), u"-c"_s, u"copy"_s, u"-copyinkf"_s, u"-bsf:v"_s, u"noise=drop='not(key)',filter_units=pass_types=%1"_s.arg(resets), u"-f"_s, u"framecrc"_s, u"-"_s});
    const size_t soundJobs = jobs.size();
    double soundStart = 0;
    qint64 partLength = 0; // seconds
    if (hasSound) {
        const Track &sound = s.media.audio[0];
        // Packets before zero are decoder lead-in and make no sound.
        soundStart = std::max(sound.seconds(sound.packets[0].pts), std::min(0.0, s.media.startTime));
        const double length = sound.seconds(sound.packets.back().pts) - soundStart;
        const int parts = length > 60 ? int(together) : 1;
        partLength = qint64(length / parts) + 1;
        // aresample keeps to the clock of files with gaps or overlaps, such as those made by joining others.
        for (int i = 0; i < parts; ++i) {
            QStringList job{u"-v"_s, u"error"_s, u"-discard:v"_s, u"all"_s};
            if (i > 0)
                job << u"-ss"_s << QString::number(soundStart - s.media.startTime + double(i * partLength), 'f', 6);
            job << u"-i"_s << path << u"-map"_s << u"0:%1"_s.arg(sound.index) << u"-af"_s << u"aresample=async=1:min_hard_comp=0.02"_s << u"-ac"_s << u"1"_s << u"-ar"_s << QString::number(waveRate);
            if (i + 1 < parts)
                job << u"-t"_s << QString::number(partLength);
            jobs.push_back(job << u"-f"_s << u"s16le"_s << u"-"_s);
        }
    }
    const auto said = runTogether(u"ffmpeg"_s, jobs);
    if (!resets.isEmpty())
        keepResets(video, said.front());

    s.cuts = cutsOf(video.packets);
    s.exact = canMatch(s.media) && isMp4(path) && video.seconds(longestGap(s.cuts)) <= longestEncoded && canMixSettings(path);
    s.marks = marksOf(video.packets, s.cuts, s.exact);

    const int64_t first = s.cuts.front().tick;
    for (const Mark &m : s.marks)
        s.times.push_back(video.seconds(m.tick - first));
    for (const Packet &p : video.packets) {
        if (p.pts >= first)
            s.frames.push_back(video.seconds(p.pts - first));
    }
    std::ranges::sort(s.frames);
    if (hasSound) {
        for (size_t i = soundJobs; i < said.size(); ++i) {
            s.peaks.resize(qsizetype(i - soundJobs) * partLength * peaksPerSecond, '\0');
            s.peaks += peaksOf(said[i]);
        }
        s.peaksStart = soundStart - video.seconds(first);
    }
    s.playerStart = playerStart(s.media, first);
    return s;
}

double writeResult(const Source &s, const Pieces &pieces, const QString &out)
{
    const Plan plan = makePlan(s.media, s.cuts, s.marks, pieces);
    const QString list = out + u".txt"_s;
    QStringList encoded;
    struct Cleaner {
        const QString &list;
        const QStringList &encoded;
        ~Cleaner()
        {
            QFile::remove(list);
            for (const QString &e : encoded)
                QFile::remove(e);
        }
    } cleaner{list, encoded};

    std::vector<QStringList> jobs;
    for (size_t i = 0; i < plan.parts.size(); ++i) {
        if (plan.parts[i].kind != Part::Encoded)
            continue;
        encoded << encodedPath(out, i);
        jobs.push_back(encodeArgs(s, plan.parts[i], encoded.back()));
    }
    runTogether(u"ffmpeg"_s, jobs);

    const Layout layout = writeList(s, plan, out, list);
    QStringList args{u"-v"_s, u"error"_s, u"-y"_s, u"-copyts"_s, u"-f"_s, u"concat"_s, u"-safe"_s, u"0"_s, u"-auto_convert"_s, u"0"_s, u"-i"_s, list, u"-i"_s, s.path,
                     u"-map_metadata"_s, u"1"_s, u"-map_chapters"_s, u"-1"_s, u"-c"_s, u"copy"_s, u"-copyinkf"_s};
    const auto addTrack = [&](const QString &name, const Track &t, const std::vector<Run> &runs) {
        args << u"-map"_s << u"0:%1"_s.arg(t.index) << u"-bsf:"_s + name << packetFilter(runs, layout.offsets(t)) << u"-map_metadata:s:"_s + name
             << u"1:s:%1"_s.arg(t.index);
    };
    addTrack(u"v:0"_s, s.media.video, plan.video);
    std::vector<size_t> kept;
    for (size_t i = 0; i < plan.audio.size(); ++i) {
        if (plan.audio[i].empty())
            continue;
        addTrack(u"a:%1"_s.arg(kept.size()), s.media.audio[i], plan.audio[i]);
        kept.push_back(i);
    }
    run(u"ffmpeg"_s, args << out);
    if (!encoded.isEmpty() && !addSettings(out, encoded))
        throw mismatch();

    const Media got = readMedia(out);
    const auto wanted = plannedPackets(s.media.video, plan, plan.video, out);
    if (got.audio.size() != kept.size() || wanted.empty())
        throw mismatch();
    // Matroska can't store negative times and moves every track by the same amount.
    const double base = got.video.seconds(got.video.packets[0].pts) - s.media.video.seconds(wanted[0].pts);
    checkPackets(s.media.video, wanted, got.video, base);
    for (size_t k = 0; k < kept.size(); ++k) {
        const Track &source = s.media.audio[kept[k]];
        checkPackets(source, plannedPackets(source, plan, plan.audio[kept[k]], out), got.audio[k], base);
    }
    return playerStart(got, std::ranges::min(got.video.packets, {}, &Packet::pts).pts);
}
