// Uses the real window on a real video, as a person would, and checks which frame is on screen.
// Every frame of the video has its number drawn as ten black or white bars.
#include "window.h"

#include <QApplication>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>
#include <clocale>

class WindowTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_folder;
    QString m_video = m_folder.filePath("it's a vídeo.mp4");
    std::unique_ptr<Window> m_window;

    static constexpr int fps = 25;

    Timeline *timeline() { return m_window->timeline(); }
    Player *player() { return m_window->player(); }

    // The number in the frame on screen, or -1.
    int shown()
    {
        const QImage image = player()->frame();
        if (image.isNull())
            return -1;
        const double scale = std::min(image.width() / 320.0, image.height() / 180.0);
        const double left = (image.width() - 320 * scale) / 2;
        int number = 0;
        for (int bit = 0; bit < 10; ++bit)
            number |= (qGray(image.pixel(int(left + (bit * 32 + 16) * scale), image.height() / 2)) > 127) << bit;
        return number;
    }

    void drag(QPoint from, QPoint to)
    {
        QTest::mousePress(timeline(), Qt::LeftButton, {}, from);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(timeline(), from + (to - from) * i / 10);
        QTest::mouseRelease(timeline(), Qt::LeftButton, {}, to);
    }
    void click(const char *name) { QTest::mouseClick(m_window->findChild<QPushButton *>(name), Qt::LeftButton); }
    void key(Qt::Key k, Qt::KeyboardModifiers m = {}) { QTest::keyClick(m_window.get(), k, m); }
    int mark(int bound) { return m_window->edit().bounds()[size_t(bound)].mark; }
    QStringList hidden() { return QDir(m_folder.path()).entryList({".easycut*"}, QDir::Files | QDir::Hidden); }

#define SHOWS(number) QTRY_COMPARE_WITH_TIMEOUT(shown(), number, 15000)
#define DONE() QTRY_VERIFY_WITH_TIMEOUT(!m_window->isBusy(), 60000)

private slots:
    void initTestCase()
    {
        QProcess ffmpeg;
        ffmpeg.start("ffmpeg", {"-v", "error", "-f", "lavfi", "-i", "color=black:s=320x180:r=25:d=20,format=yuv420p,geq=lum='if(bitand(N,pow(2,floor(X/32))),235,16)':cb=128:cr=128",
                                "-f", "lavfi", "-i", "sine=440:r=48000:d=20", "-c:v", "libx264", "-preset", "veryfast", "-g", "50", "-bf", "3", "-c:a", "aac", m_video});
        QVERIFY2(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, ffmpeg.readAllStandardError());
        m_window = std::make_unique<Window>();
        m_window->show();
        // Shortcuts only work in the active window.
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
    }

    void everyButtonHasATip()
    {
        for (const QPushButton *b : m_window->findChildren<QPushButton *>())
            QVERIFY2(!b->toolTip().isEmpty(), qPrintable(b->text()));
    }

    void badFilesAreExplained()
    {
        QFile bad(m_folder.filePath("bad.mp4"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("not a video");
        bad.close();
        m_window->open(bad.fileName());
        DONE();
        QVERIFY(m_window->findChild<QLabel *>("toast")->isVisible());
        QVERIFY(m_window->findChild<QPushButton *>("open")->isVisible());
    }

    void opening()
    {
        m_window->open(m_video);
        DONE();
        QCOMPARE(m_window->edit().total(), 20.0);
        SHOWS(0);
        QVERIFY(!m_window->isChanged());
    }

    void seekingWhileOpening()
    {
        player()->open(m_video, 0, 0, false);
        player()->seek(2);
        SHOWS(50);
        player()->open(m_video, 0, 1, false);
        SHOWS(25);
    }

    // What mpv says about the first ones is not taken for the last one.
    void seekingManyTimes()
    {
        for (int i = 0; i < 60; ++i) {
            const double time = i % 2 ? 15 : 3;
            player()->seek(time);
            for (int j = 0; j < 5; ++j) {
                QCoreApplication::processEvents();
                QCOMPARE(player()->time(), time);
            }
            QThread::msleep(i % 8 * 10); // a busy window, that hears of this seek after the next one
        }
        SHOWS(375);
    }

    void goingFrameByFrame()
    {
        QTest::mouseClick(timeline(), Qt::LeftButton, {}, timeline()->pointAt(5.01));
        QTRY_VERIFY(shown() >= 124 && shown() <= 126);
        QTest::qWait(300);
        const int at = shown();
        key(Qt::Key_Right);
        SHOWS(at + 1);
        key(Qt::Key_Left);
        SHOWS(at);
        key(Qt::Key_Left);
        SHOWS(at - 1);
        key(Qt::Key_Right, Qt::ShiftModifier);
        SHOWS(at - 1 + fps);
    }

    void doubleSpeed()
    {
        key(Qt::Key_2);
        const double from = player()->time();
        key(Qt::Key_Space);
        QTRY_VERIFY(player()->time() > from + 0.1);
        const double start = player()->time();
        QTest::qWait(1500);
        const double went = player()->time() - start;
        key(Qt::Key_Space);
        QTRY_VERIFY(player()->isPaused());
        QVERIFY2(went > 2.5 && went < 3.5, qPrintable(QString::number(went)));
        key(Qt::Key_1);
    }

    void pausingRightAfterPlaying()
    {
        player()->setPaused(false);
        key(Qt::Key_Space);
        QVERIFY(player()->isPaused());
        QTest::qWait(300);
        QVERIFY(player()->isPaused());
    }

    // Dragging an edge shows the last frame that stays, or the first one after the piece.
    void selecting()
    {
        drag(timeline()->pointAt(4), timeline()->pointAt(6.52));
        QVERIFY(timeline()->selection());
        int from = timeline()->selection()->from, to = timeline()->selection()->to;
        QVERIFY(std::abs(from - 100) <= 1 && std::abs(to - 163) <= 1);
        SHOWS(to);
        click("toAfter");
        SHOWS(to + 1);
        click("fromBefore");
        SHOWS(from - 2);
        // Exactly 101 to 163, far from any keyframe.
        for (int i = 0; timeline()->selection()->from != 101 && i < 9; ++i)
            click(timeline()->selection()->from < 101 ? "fromAfter" : "fromBefore");
        for (int i = 0; timeline()->selection()->to != 163 && i < 9; ++i)
            click(timeline()->selection()->to < 163 ? "toAfter" : "toBefore");
        QCOMPARE(*timeline()->selection(), (Selection{101, 163}));
    }

    void removing()
    {
        click("remove");
        DONE();
        QCOMPARE(m_window->edit().pieces(), (Pieces{{0, 101}, {163, 500}}));
        QTRY_VERIFY(!player()->isPaused()); // the cut is played right away
        QTRY_VERIFY(player()->time() > 2.2);
        key(Qt::Key_Space);
        QTRY_VERIFY(player()->isPaused());
        checkAround(4.04, 100, 163);
        QTRY_COMPARE(hidden().size(), 1);
    }

    // Walks over a cut: the frame numbers jump exactly there.
    void checkAround(double time, int before, int after)
    {
        const Edit &e = m_window->edit();
        player()->seek(e.frameBefore(e.frameBefore(time)));
        SHOWS(before - 1);
        key(Qt::Key_Right);
        SHOWS(before);
        key(Qt::Key_Right);
        SHOWS(after);
        key(Qt::Key_Right);
        SHOWS(after + 1);
    }

    void undoAndRedo()
    {
        key(Qt::Key_Z, Qt::ControlModifier);
        DONE();
        QCOMPARE(m_window->edit().pieces(), (Pieces{{0, 500}}));
        QCOMPARE(*timeline()->selection(), (Selection{101, 163}));
        QVERIFY(!m_window->isChanged());
        key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        DONE();
        QCOMPARE(m_window->edit().pieces(), (Pieces{{0, 101}, {163, 500}}));
        QVERIFY(m_window->isChanged());
    }

    // A mark is exact even if the piece is dropped some pixels away, and the picture shows where.
    void droppingOnAMark()
    {
        const Pieces before = m_window->edit().pieces();
        timeline()->zoom(1000);
        player()->seek(m_window->edit().bounds()[301].time);
        SHOWS(mark(301));
        QTest::qWait(200);
        key(Qt::Key_M);
        key(Qt::Key_M);
        QVERIFY(!timeline()->hasFlag(player()->time()));
        key(Qt::Key_M);
        QVERIFY(timeline()->hasFlag(player()->time()));
        player()->seek(0);
        SHOWS(0);
        timeline()->setSelection(Selection{20, 60});
        const QPoint near = timeline()->pointAt(m_window->edit().bounds()[301].time) + QPoint(6, 0);

        // Giving up leaves the video where it was.
        QTest::mousePress(timeline(), Qt::LeftButton, {}, timeline()->gripCenter());
        QTest::mouseMove(timeline(), near);
        SHOWS(mark(300));
        key(Qt::Key_Escape);
        SHOWS(0);
        QTest::mouseRelease(timeline(), Qt::LeftButton, {}, near);
        QVERIFY(!m_window->isBusy());

        drag(timeline()->gripCenter(), near);
        DONE();
        QCOMPARE(m_window->edit().pieces(), (Pieces{{0, 20}, {60, 101}, {163, 363}, {20, 60}, {363, 500}}));
        // The mark stays with its frame, now after the piece.
        QVERIFY(timeline()->hasFlag(m_window->edit().bounds()[301].time));
        key(Qt::Key_Z, Qt::ControlModifier);
        DONE();
        QCOMPARE(m_window->edit().pieces(), before);
        player()->seek(m_window->edit().bounds()[301].time);
        QTest::qWait(300);
        key(Qt::Key_M);
    }

    void moving()
    {
        timeline()->setSelection(Selection{20, 60});
        timeline()->zoom(1000);
        // Letting go over the piece itself leaves everything as it was.
        drag(timeline()->gripCenter(), timeline()->pointAt(1.6));
        QVERIFY(!m_window->isBusy());
        drag(timeline()->gripCenter(), timeline()->pointAt(9));
        DONE();
        const Pieces &p = m_window->edit().pieces();
        QCOMPARE(p.size(), size_t(5));
        QCOMPARE(p[0], (Piece{0, 20}));
        QCOMPARE(p[1], (Piece{60, 101}));
        QCOMPARE(p[3], (Piece{20, 60}));
        key(Qt::Key_Space);
        QTRY_VERIFY(player()->isPaused());
        checkAround(0.8, 19, 60);
        const double at = m_window->edit().joins()[2];
        checkAround(at, p[2].end - 1, 20);
    }

    void saving()
    {
        key(Qt::Key_S, Qt::ControlModifier);
        QVERIFY(!m_window->isChanged());
        QCOMPARE(QFileInfo(m_window->savedPath()).fileName(), "it's a vídeo (cut).mp4");
        QVERIFY(QFileInfo::exists(m_window->savedPath()));
        QTRY_COMPARE(hidden(), QStringList());
        // It can still be watched and changed.
        QTest::qWait(300);
        player()->seek(0);
        SHOWS(0);
        timeline()->setSelection(Selection{0, 10});
        key(Qt::Key_Delete);
        DONE();
        player()->setPaused(true);
        player()->seek(0);
        SHOWS(10);

        // Saving again never touches what is already there.
        QFile first(m_folder.filePath("it's a vídeo (cut).mp4"));
        QVERIFY(first.open(QIODevice::ReadOnly));
        const QByteArray before = first.readAll();
        first.close();
        key(Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(QFileInfo(m_window->savedPath()).fileName(), "it's a vídeo (cut 2).mp4");
        QVERIFY(first.open(QIODevice::ReadOnly));
        QVERIFY(first.readAll() == before);
    }

    // As phones record: the pixels lie on a side and the file says how to turn them.
    void videoOnItsSide()
    {
        QFile file(m_video);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        const qsizetype matrix = bytes.indexOf("tkhd") + 4 + 40;
        const quint32 quarterTurn[] = {0, 0x10000, 0, 0xffff0000, 0, 0, 180 << 16, 0, 0x40000000};
        for (int i = 0; i < 9; ++i)
            qToBigEndian(quarterTurn[i], bytes.data() + matrix + 4 * i);
        QFile turned(m_folder.filePath("phone.mp4"));
        QVERIFY(turned.open(QIODevice::WriteOnly));
        turned.write(bytes);
        turned.close();

        m_window->open(turned.fileName());
        DONE();
        timeline()->setSelection(Selection{10, 20});
        key(Qt::Key_Delete);
        DONE();
        player()->setPaused(true);
        player()->seek(0.4);
        // The bars go from top to bottom now.
        const auto shownOnItsSide = [&] {
            const QImage image = player()->frame();
            int number = 0;
            for (int bit = 0; bit < 10; ++bit)
                number |= (qGray(image.pixel(image.width() / 2, int((bit + 0.5) * image.height() / 10))) > 127) << bit;
            return qGray(image.pixel(2, 2)) < 10 ? number : -1;
        };
        QTRY_COMPARE_WITH_TIMEOUT(shownOnItsSide(), 20, 15000);
    }

    void closing()
    {
        m_window.reset();
        QCOMPARE(hidden(), QStringList());
        QCOMPARE(QDir(m_folder.path()).entryList(QDir::Files).size(), 5);
    }
};

int main(int argc, char *argv[])
{
    qputenv("EASYCUT_MUTE", "1");
    QApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    WindowTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "window.moc"
