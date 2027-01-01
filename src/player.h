// Plays a video with libmpv. It knows nothing about cuts: it is given the finished file.
#pragma once

#include <QImage>
#include <QMutex>
#include <QWidget>
#include <atomic>
#include <thread>

struct mpv_handle;
struct mpv_render_context;

class Player : public QWidget
{
    Q_OBJECT

public:
    explicit Player(QWidget *parent = nullptr);
    ~Player() override;

    // Shows `path` at `time`. `start` is what the file's own clock says at its first frame; all
    // the times here are counted from that frame.
    void open(const QString &path, double start, double time, bool play);
    void close();
    // Corrects `start` of the open file, once it is known.
    void setStart(double start) { m_start = start; }

    double time() const { return m_time; }
    bool isPaused() const { return m_paused; }
    void setPaused(bool paused);
    // Shows exactly the frame that appears at `time`.
    void seek(double time);
    // Only how fast it is watched, with the pitch of the voices kept. The file is never touched.
    void setSpeed(double speed);

    // The frame on screen, for the tests.
    QImage frame() const;

signals:
    void timeChanged();
    void pausedChanged();
    void clicked();
    // A file has been opened, so the one before it is not in use any more.
    void opened();
    void failed(const QString &message);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;

private:
    void readRotation();
    QString fileTime(double time) const;
    void command(const QStringList &args, quint64 id = 0);
    void readEvents();
    void drawFrames();
    void wake();

    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_render = nullptr;
    double m_start = 0;
    double m_time = 0;
    bool m_paused = true;
    bool m_loading = false;
    quint64 m_lastSeek = 0;
    bool m_seekStarted = false; // mpv has taken the last one, so what it says next is about it
    bool m_seeking = false; // the clock still says where it was before

    // mpv draws in its own thread, so a busy window never delays the picture or the sound.
    std::thread m_drawing;
    std::atomic<int> m_rotation = 0; // degrees, clockwise
    std::atomic<bool> m_quit = false;
    std::atomic<quint64> m_size = 0; // width and height in pixels
    std::atomic<int> m_wakes = 0;
    mutable QMutex m_lock;
    QImage m_frame;
};
