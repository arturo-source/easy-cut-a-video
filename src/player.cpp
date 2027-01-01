#include "player.h"

#include <QMouseEvent>
#include <QPainter>
#include <mpv/client.h>
#include <mpv/render.h>

using namespace Qt::StringLiterals;

Player::Player(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(320, 120);

    m_mpv = mpv_create();
    if (!m_mpv)
        qFatal("libmpv could not start. LC_NUMERIC has to be \"C\".");
    const std::pair<const char *, const char *> options[] = {
        {"vo", "libmpv"}, {"pause", "yes"}, {"keep-open", "yes"}, {"hr-seek", "yes"}, {"osd-level", "0"},
        // Each frame is asked for when it is due, not earlier to wait for its moment while drawing.
        {"video-timing-offset", "0"},
        // Drawing in memory, mpv crashes with videos that have to be turned, as those of phones.
        // They are turned here.
        {"video-rotate", "no"},
        {"sid", "no"}, {"audio-display", "no"}, {"audio-pitch-correction", "yes"}, {"config", "no"}, {"load-scripts", "no"},
        {"input-default-bindings", "no"}, {"input-vo-keyboard", "no"}, {"terminal", "no"}, {"ytdl", "no"}, {"audio-client-name", "Easy Cut"},
    };
    // The video is decoded without the graphics card, which is its default: fast enough for 4K at
    // double speed, and it doesn't depend on how each card and driver take a cut.
    for (const auto &[name, value] : options)
        mpv_set_option_string(m_mpv, name, value);
    // Without a sound card the video still has to play at its speed.
    mpv_set_option_string(m_mpv, "audio-fallback-to-null", "yes");
    if (qEnvironmentVariableIsSet("EASYCUT_MUTE"))
        mpv_set_option_string(m_mpv, "ao", "null");
    if (mpv_initialize(m_mpv) < 0)
        qFatal("libmpv could not start.");
    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_set_wakeup_callback(m_mpv, [](void *self) {
        QMetaObject::invokeMethod(static_cast<Player *>(self), &Player::readEvents, Qt::QueuedConnection);
    }, this);

    // mpv draws in memory. It is fast enough for 4K at double speed and, unlike OpenGL, works the
    // same on every system, also without a graphics card.
    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_SW)}, {}};
    if (mpv_render_context_create(&m_render, m_mpv, params) < 0)
        qFatal("libmpv can't draw.");
    mpv_render_context_set_update_callback(m_render, [](void *self) { static_cast<Player *>(self)->wake(); }, this);
    m_drawing = std::thread(&Player::drawFrames, this);
}

Player::~Player()
{
    mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
    mpv_render_context_set_update_callback(m_render, nullptr, nullptr);
    m_quit = true;
    wake();
    m_drawing.join();
    mpv_render_context_free(m_render);
    mpv_terminate_destroy(m_mpv);
}

void Player::wake()
{
    ++m_wakes;
    m_wakes.notify_one();
}

void Player::drawFrames()
{
    int seen = 0;
    while (true) {
        m_wakes.wait(seen);
        seen = m_wakes;
        if (m_quit)
            return;
        // Draws even if this says that there is no new frame: mpv forgets to mention one that had to
        // wait for more than 0.2 s, and the picture would be left behind.
        mpv_render_context_update(m_render);
        const quint64 both = m_size;
        int size[] = {int(both >> 32), int(both & 0xffffffff)};
        const int rotation = m_rotation;
        if (rotation % 180)
            std::swap(size[0], size[1]);
        if (size[0] < 1 || size[1] < 1)
            continue;
        QImage image(size[0], size[1], QImage::Format_RGB32);
        size_t stride = size_t(image.bytesPerLine());
        int wait = 0;
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &wait},
            {MPV_RENDER_PARAM_SW_SIZE, size},
            {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char *>("bgr0")},
            {MPV_RENDER_PARAM_SW_STRIDE, &stride},
            {MPV_RENDER_PARAM_SW_POINTER, image.bits()},
            {},
        };
        if (mpv_render_context_render(m_render, params) < 0)
            continue;
        if (rotation)
            image = image.transformed(QTransform().rotate(rotation));
        {
            const QMutexLocker locked(&m_lock);
            m_frame = std::move(image);
        }
        QMetaObject::invokeMethod(this, qOverload<>(&QWidget::update), Qt::QueuedConnection);
    }
}

QImage Player::frame() const
{
    const QMutexLocker locked(&m_lock);
    return m_frame;
}

void Player::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QImage image = frame();
    if (image.isNull())
        p.fillRect(rect(), Qt::black);
    else
        p.drawImage(rect(), image);
}

void Player::resizeEvent(QResizeEvent *)
{
    const QSize pixels = size() * devicePixelRatio();
    m_size = quint64(pixels.width()) << 32 | quint64(pixels.height());
    wake();
}

void Player::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
        emit clicked();
}

void Player::command(const QStringList &args, quint64 id)
{
    std::vector<QByteArray> bytes;
    for (const QString &a : args)
        bytes.push_back(a.toUtf8());
    std::vector<const char *> list;
    for (const QByteArray &b : bytes)
        list.push_back(b.constData());
    list.push_back(nullptr);
    mpv_command_async(m_mpv, id, list.data());
}

// Negative times would count from the end.
QString Player::fileTime(double time) const
{
    return QString::number(std::max(0.0, time + m_start), 'f', 6);
}

void Player::open(const QString &path, double start, double time, bool play)
{
    m_start = start;
    m_time = time;
    m_loading = true;
    m_seeking = false;
    mpv_set_property_string(m_mpv, "start", fileTime(time).toUtf8().constData());
    setPaused(!play);
    command({u"loadfile"_s, path});
    emit timeChanged();
}

void Player::close()
{
    command({u"stop"_s});
}

void Player::setPaused(bool paused)
{
    int flag = paused;
    mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &flag);
    // Right now and not when mpv tells, or pressing play twice quickly would play twice.
    m_paused = paused;
    emit pausedChanged();
}

void Player::seek(double time)
{
    m_time = time;
    m_seeking = true;
    m_seekStarted = false;
    // mpv ignores this while it opens a file, so it waits until then.
    if (!m_loading)
        command({u"seek"_s, fileTime(time), u"absolute+exact"_s}, ++m_lastSeek);
    emit timeChanged();
}

void Player::setSpeed(double speed)
{
    mpv_set_property(m_mpv, "speed", MPV_FORMAT_DOUBLE, &speed);
}

void Player::readRotation()
{
    int64_t degrees = 0;
    mpv_get_property(m_mpv, "current-tracks/video/demux-rotation", MPV_FORMAT_INT64, &degrees);
    if (m_rotation.exchange(int(degrees)) != degrees)
        wake();
}

void Player::readEvents()
{
    while (true) {
        const mpv_event *event = mpv_wait_event(m_mpv, 0);
        switch (event->event_id) {
        case MPV_EVENT_NONE:
            return;
        case MPV_EVENT_FILE_LOADED:
            m_loading = false;
            readRotation();
            if (m_seeking)
                seek(m_time);
            emit opened();
            break;
        case MPV_EVENT_COMMAND_REPLY:
            if (event->reply_userdata == m_lastSeek && m_lastSeek) {
                m_seekStarted = true;
                if (event->error < 0)
                    m_seeking = false;
            }
            break;
        case MPV_EVENT_PLAYBACK_RESTART:
            if (m_seekStarted)
                m_seeking = false;
            break;
        case MPV_EVENT_END_FILE: {
            const auto *end = static_cast<mpv_event_end_file *>(event->data);
            if (end->reason == MPV_END_FILE_REASON_ERROR)
                emit failed(QString::fromUtf8(mpv_error_string(end->error)));
            break;
        }
        case MPV_EVENT_PROPERTY_CHANGE: {
            const auto *property = static_cast<mpv_event_property *>(event->data);
            if (!property->data)
                break;
            const QByteArrayView name(property->name);
            if (name == "time-pos" && !m_loading && !m_seeking) {
                m_time = *static_cast<double *>(property->data) - m_start;
                emit timeChanged();
            } else if (name == "pause") {
                // As it is now. The event may be older than the last change.
                int paused = m_paused;
                mpv_get_property(m_mpv, "pause", MPV_FORMAT_FLAG, &paused);
                m_paused = paused;
                emit pausedChanged();
            }
            break;
        }
        default:
            break;
        }
    }
}
