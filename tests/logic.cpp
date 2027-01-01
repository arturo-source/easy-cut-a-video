// The rules of cutting, without files.
#include "edit.h"

#include <QRandomGenerator>
#include <QTest>
#include <cmath>

// `n` frames at 25 fps (40 ticks of 1 ms), a keyframe every `gop`, no reordering.
static Track simpleVideo(int n, int gop)
{
    Track t;
    t.codec = "h264";
    t.den = 1000;
    for (int i = 0; i < n; ++i)
        t.packets.push_back({i * 40, 40, 1, i % gop == 0});
    return t;
}

// AAC at 48 kHz: packets of 1024 samples, the first one before time zero.
static Track aac(int n)
{
    Track t;
    t.index = 1;
    t.den = 48000;
    for (int i = 0; i < n; ++i)
        t.packets.push_back({i * 1024 - 1024, 1024, 1, true});
    return t;
}

static std::vector<Packet> shownAs(const std::vector<int> &order, const std::vector<int> &keys)
{
    std::vector<Packet> packets;
    for (int i = 0; i < int(order.size()); ++i)
        packets.push_back({order[i], 1, 1, std::ranges::find(keys, i) != keys.end()});
    return packets;
}

static Source sourceOf(Media media, bool exact)
{
    Source s;
    s.media = std::move(media);
    s.exact = exact;
    s.cuts = cutsOf(s.media.video.packets);
    s.marks = marksOf(s.media.video.packets, s.cuts, exact);
    for (const Mark &m : s.marks)
        s.times.push_back(s.media.video.seconds(m.tick));
    for (const Packet &p : s.media.video.packets)
        s.frames.push_back(s.media.video.seconds(p.pts));
    return s;
}

static Plan planOf(const Source &s, const Pieces &pieces) { return makePlan(s.media, s.cuts, s.marks, pieces); }

class Logic : public QObject
{
    Q_OBJECT

private slots:
    void onlyPositionsThatLeaveNoHoleAreCuts()
    {
        // Shown order 0 1 2 3 4, stored as I0 P2 B1 P4 B3, then a keyframe.
        const auto cuts = cutsOf(shownAs({0, 2, 1, 4, 3, 5}, {0, 5}));
        QCOMPARE(cuts, (std::vector<Cut>{{0, true}, {1, false}, {3, false}, {5, true}, {6, false}}));
    }

    void aKeyframeFollowedByEarlierFramesIsNotACut()
    {
        const auto cuts = cutsOf(shownAs({0, 1, 4, 2, 3, 5}, {0, 2}));
        QCOMPARE(std::ranges::count(cuts, true, &Cut::reset), 1);
    }

    void aPieceCannotStartBetweenResetsUnlessAnyFrameIsAMark()
    {
        QVERIFY_THROWS_EXCEPTION(Problem, planOf(sourceOf({simpleVideo(100, 10), {}, {}, 0}, false), {{5, 20}}));
        planOf(sourceOf({simpleVideo(100, 10), {}, {}, 0}, true), {{5, 20}});
    }

    void onlyTheFramesBeforeTheNextResetAreEncoded()
    {
        const Plan p = planOf(sourceOf({simpleVideo(100, 10), {}, {}, 0}, true), {{0, 13}, {27, 50}, {61, 64}});
        QCOMPARE(p.parts, (std::vector<Part>{{Part::Source, 0, 520}, {Part::Encoded, 1080, 1200}, {Part::Source, 1080, 2000}, {Part::Encoded, 2440, 2560}, {Part::Source, 2440, 2560}}));
        QCOMPARE(p.video, (std::vector<Run>{{0, 520, 0, 0}, {0, 120, 520, 1}, {1200, 2000, -560, 2}, {0, 120, 1440, 3}}));
    }

    void framesThatNeedLaterOnesAreEncodedAtTheEnd()
    {
        // Shown order 0 1 2 3 4 5, stored as I0 P2 B1 P4 B3 P5.
        Media media{simpleVideo(1, 1), {}, {}, 0};
        media.video.packets = shownAs({0, 2, 1, 4, 3, 5}, {0});
        const Plan p = planOf(sourceOf(media, true), {{0, 4}});
        QCOMPARE(p.parts, (std::vector<Part>{{Part::Source, 0, 4}, {Part::Encoded, 3, 4}}));
        QCOMPARE(p.video, (std::vector<Run>{{0, 3, 0, 0}, {0, 1, 3, 1}}));
    }

    void movingBackReadsTheSourceAgain()
    {
        const Plan p = planOf(sourceOf({simpleVideo(30, 10), {}, {}, 0}, true), {{10, 30}, {0, 10}});
        QCOMPARE(p.parts, (std::vector<Part>{{Part::Source, 400, 1200}, {Part::Source, 0, 400}}));
        QCOMPARE(packetFilter(p.video, {0, 60000}),
                 "noise=drop='not(0+between(pts,400,1199)+between(pts,60000,60399))',setts=pts='PTS+gte(PTS,400)*(-400)+gte(PTS,60000)*(-58800)'"
                 ":dts='max(DTS+gte(PTS,400)*(-400)+gte(PTS,60000)*(-58800),PREV_OUTDTS+1)'");
    }

    // Whatever the cuts, sound has no gaps and is never more than half a packet from its picture.
    void soundNeverDrifts()
    {
        const Source s = sourceOf({simpleVideo(3000, 50), {aac(5700)}, {}, 0}, true);
        QRandomGenerator random(7);
        for (int round = 0; round < 200; ++round) {
            Pieces pieces;
            for (int i = random.bounded(1, 41); i > 0; --i) {
                const int start = random.bounded(2950);
                pieces.push_back({start, start + random.bounded(1, 41)});
            }
            const Plan p = planOf(s, pieces);
            std::optional<int64_t> written;
            for (const Run &r : p.audio[0]) {
                if (written)
                    QCOMPARE(r.from + r.shift, *written);
                written = r.to - 1 + 1024 + r.shift;
                // The pieces with this stretch of sound say how far it should have moved.
                double off = 1e9;
                int64_t out = 0;
                for (const Piece &q : pieces) {
                    const double ms = double(r.from) / 48;
                    if (ms >= q.start * 40 - 50 && ms <= q.end * 40 + 50)
                        off = std::min(off, std::abs(double(r.shift) / 48 - double(out - q.start * 40)));
                    out += (q.end - q.start) * 40;
                }
                QVERIFY2(off <= 10.7, qPrintable(QString::number(off)));
            }
        }
    }

    void removingAndMoving()
    {
        const Source s = sourceOf({simpleVideo(100, 10), {}, {}, 0}, true);
        const Edit whole(s, {{0, 100}});
        QCOMPARE(whole.removed(20, 30), (Pieces{{0, 20}, {30, 100}}));
        QCOMPARE(whole.removed(0, 30), (Pieces{{30, 100}}));
        QCOMPARE(whole.removed(0, 100), Pieces{});
        QCOMPARE(whole.moved(20, 30, 50), (Pieces{{0, 20}, {30, 50}, {20, 30}, {50, 100}}));
        QCOMPARE(whole.moved(20, 30, 0), (Pieces{{20, 30}, {0, 20}, {30, 100}}));
        QCOMPARE(whole.moved(20, 30, 100), (Pieces{{0, 20}, {30, 100}, {20, 30}}));

        // Cutting across an earlier cut, and putting a piece back where it was.
        const Edit cut(s, {{0, 20}, {30, 100}});
        QCOMPARE(cut.total(), 3.6);
        QCOMPARE(cut.removed(15, 25), (Pieces{{0, 15}, {35, 100}}));
        const Edit moved(s, {{0, 20}, {30, 50}, {20, 30}, {50, 100}});
        QCOMPARE(moved.moved(40, 50, 20), (Pieces{{0, 100}}));
    }

    void framesAroundACut()
    {
        const Source s = sourceOf({simpleVideo(100, 10), {}, {}, 0}, true);
        const Edit cut(s, {{0, 20}, {30, 100}});
        const auto same = [](double a, double b) { return std::abs(a - b) < 1e-9; };
        QVERIFY(same(cut.frameAt(0.81), 0.80));
        QVERIFY(same(cut.frameBefore(0.80), 0.76));
        QVERIFY(same(cut.frameAfter(0.76), 0.80));
        QVERIFY(same(cut.frameBefore(0), 0));
        QVERIFY(same(cut.frameAfter(3.56), 3.56));
        QCOMPARE(cut.nearest(0.81), 20);
        QCOMPARE(cut.bounds()[20].mark, 30);
    }

    void edgesWithoutExactCuts()
    {
        const Source s = sourceOf({simpleVideo(100, 10), {}, {}, 0}, false);
        const Edit whole(s, {{0, 100}});
        QCOMPARE(whole.nearestStart(0.9), 20);
        QCOMPARE(whole.nearestStart(3.95), 100);
        QCOMPARE(whole.step(20, 1, true), 30);
        QCOMPARE(whole.step(20, -5, true), 0);
        QCOMPARE(whole.step(20, 1, false), 21);
    }
};

QTEST_APPLESS_MAIN(Logic)
#include "logic.moc"
