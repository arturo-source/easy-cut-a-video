#include "timeline.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <utility>

using namespace Qt::StringLiterals;

namespace {

constexpr double rulerHeight = 26;
constexpr double overviewHeight = 40;
constexpr double spacing = 9;
constexpr double reach = 9; // pixels around an edge where it can be grabbed
constexpr double attraction = 9; // pixels
constexpr double shortestView = 2;

} // namespace

QString clockText(double seconds, int decimals)
{
    const qint64 unit = std::llround(std::pow(10, decimals));
    const qint64 all = std::llround(std::max(0.0, seconds) * double(unit));
    const qint64 s = all / unit;
    const auto two = [](qint64 n) { return u"%1"_s.arg(n, 2, 10, QChar(u'0')); };
    QString text = s >= 3600 ? QString::number(s / 3600) + u':' + two(s / 60 % 60) : QString::number(s / 60);
    text += u':' + two(s % 60);
    return decimals ? text + u'.' + u"%1"_s.arg(all % unit, decimals, 10, QChar(u'0')) : text;
}

Timeline::Timeline(QWidget *parent)
    : QWidget(parent)
{
    setFixedHeight(200);
    setMouseTracking(true);
    setAccessibleName(tr("Sound of the video. Drag to select a piece"));
    m_scroll.setInterval(30);
    connect(&m_scroll, &QTimer::timeout, this, [this] {
        const QRectF area = detail();
        const double past = m_pointer.x() > area.right() - 30 ? 1 : m_pointer.x() < area.left() + 30 ? -1 : 0;
        if (past == 0 || overview().contains(m_pointer))
            return;
        setView(m_from + past * m_span * 0.02, m_span);
        dragTo(m_pointer);
    });
    m_spin.setInterval(30);
    connect(&m_spin, &QTimer::timeout, this, [this] {
        m_angle = (m_angle + 12) % 360;
        update();
    });
}

void Timeline::setEdit(const Edit &edit, bool exact)
{
    const bool first = !m_ready;
    m_edit = edit;
    m_exact = exact;
    m_ready = !edit.pieces().empty();
    if (!m_ready)
        m_flags.clear();
    placeFlags();
    m_selection.reset();
    m_drag = Drag::None;
    ++m_version;
    setView(first ? 0 : m_from, first ? 20 : m_span);
}

void Timeline::setBusy(const QString &text)
{
    cancelDrag();
    m_busy = text;
    if (text.isEmpty())
        m_spin.stop();
    else
        m_spin.start();
    unsetCursor();
    update();
}

void Timeline::setPlayhead(double time, bool follow)
{
    m_playhead = time;
    if (follow && m_drag == Drag::None && (time > m_from + m_span * 0.9 || time < m_from))
        setView(time - m_span * 0.1, m_span);
    update();
}

void Timeline::setSelection(std::optional<Selection> selection)
{
    m_selection = selection;
    emit selectionChanged();
    update();
}

void Timeline::setEdge(Edge edge, double time)
{
    if (!m_ready || !m_busy.isEmpty())
        return;
    QString text;
    if (edge == From) {
        const int to = m_selection ? m_selection->to : int(m_edit.bounds().size()) - 1;
        m_selection = Selection{std::min(m_edit.nearest(time), to - 1), to};
    } else {
        // The picture goes on from here, so it has to be a place where it can.
        const int from = m_selection ? m_selection->from : 0;
        int to = m_edit.nearestStart(time);
        while (to <= from)
            to = m_edit.step(to, 1, true);
        m_selection = Selection{from, to};
        const double off = timeOf(to) - time;
        if (!m_exact && std::abs(off) > 0.15)
            text = tr("In this video the picture can only resume at the ▲ marks. The nearest one is %1 seconds %2.").arg(std::abs(off), 0, 'f', 1).arg(off > 0 ? tr("later") : tr("earlier"));
    }
    emit hint(text);
    emit selectionChanged();
    update();
}

void Timeline::nudge(Edge edge, int steps)
{
    if (!m_selection || !m_busy.isEmpty())
        return;
    Selection s = *m_selection;
    (edge == From ? s.from : s.to) = m_edit.step(edge == From ? s.from : s.to, steps, edge == To);
    if (s.from >= s.to)
        return;
    setSelection(s);
    emit hint({});
    emit edgeMoved(edge);
    reveal(timeOf(edge == From ? s.from : s.to));
}

void Timeline::toggleFlag(double time)
{
    if (!m_ready || !m_busy.isEmpty() || m_drag != Drag::None)
        return;
    const int bound = flagBound(time);
    const double off = timeOf(bound) - time;
    if (std::erase(m_flags, m_edit.bounds()[size_t(bound)].mark) == 0) {
        m_flags.push_back(m_edit.bounds()[size_t(bound)].mark);
        emit hint(std::abs(off) > 0.15 ? tr("Marked at the nearest ▲, %1 seconds %2: in this video pieces can only be dropped there.").arg(std::abs(off), 0, 'f', 1).arg(off > 0 ? tr("later") : tr("earlier"))
                                       : tr("Marked. What you drag near it will go exactly there."));
    } else {
        emit hint({});
    }
    placeFlags();
    update();
}

bool Timeline::hasFlag(double time) const
{
    return m_ready && !m_flagBounds.empty() && std::ranges::count(m_flagBounds, flagBound(time)) > 0;
}

void Timeline::placeFlags()
{
    m_flagBounds.clear();
    const auto &bounds = m_edit.bounds();
    for (const int flag : m_flags) {
        const auto at = std::ranges::find(bounds, flag, &Bound::mark);
        if (at != bounds.end()) // or its frame was removed, and undoing brings it back
            m_flagBounds.push_back(int(at - bounds.begin()));
    }
    emit flagsChanged();
}

std::optional<int> Timeline::snap(double time)
{
    const bool whole = m_drag == Drag::Move && m_pointer.y() >= overview().top() - spacing / 2;
    double nearest = attraction * (whole ? m_edit.total() : m_span) / std::max(1, width());
    m_snapped.reset();
    const auto attract = [&](int bound) {
        const double off = std::abs(timeOf(bound) - time);
        if (off <= nearest) {
            nearest = off;
            m_snapped = bound;
        }
    };
    attract(m_edit.nearest(m_before));
    for (const double join : m_edit.joins())
        attract(m_edit.nearest(join));
    // The last ones win when several are in the same place.
    for (const int flag : m_flagBounds)
        attract(flag);
    return m_snapped;
}

void Timeline::reveal(double time)
{
    if (time < m_from || time > m_from + m_span)
        setView(time - m_span / 3, m_span);
}

void Timeline::setView(double from, double span)
{
    const double total = m_edit.total();
    m_span = std::clamp(span, std::min(shortestView, total), std::max(total, 0.001));
    m_from = std::clamp(from, 0.0, std::max(0.0, total - m_span));
    update();
}

void Timeline::zoom(double by, std::optional<double> around)
{
    const double center = around.value_or(std::clamp(m_playhead, m_from, m_from + m_span));
    const double span = std::clamp(m_span * by, std::min(shortestView, m_edit.total()), m_edit.total());
    setView(center - (center - m_from) * span / m_span, span);
}

bool Timeline::cancelDrag()
{
    const bool was = m_drag == Drag::Move;
    m_drag = Drag::None;
    m_snapped.reset();
    if (was) {
        emit hint({});
        if (std::exchange(m_previewed, false))
            emit seekRequested(m_before);
    }
    m_target.reset();
    m_scroll.stop();
    update();
    return was;
}

// ---- Places

QRectF Timeline::detail() const { return {0, 0, double(width()), height() - overviewHeight - spacing}; }
QRectF Timeline::wave() const { return detail().adjusted(0, rulerHeight, 0, m_exact ? -4 : -14); }
QRectF Timeline::overview() const { return {0, height() - overviewHeight, double(width()), overviewHeight}; }
double Timeline::x(double time) const { return (time - m_from) / m_span * width(); }

// The handle to move the selection, over the part of it that can be seen.
QRectF Timeline::grip() const
{
    if (!m_selection)
        return {};
    const double a = std::max(0.0, x(timeOf(m_selection->from)));
    const double b = std::min(double(width()), x(timeOf(m_selection->to)));
    if (b < a)
        return {};
    const double w = fontMetrics().horizontalAdvance(tr("Drag to move")) + 44;
    return {std::clamp((a + b - w) / 2, 2.0, std::max(2.0, width() - w - 2)), 2, w, rulerHeight - 4};
}

double Timeline::timeAt(QPointF point) const
{
    const double part = std::clamp(point.x() / std::max(1, width()), 0.0, 1.0);
    const bool whole = m_drag == Drag::Overview || (m_drag != Drag::Resize && m_drag != Drag::Select && point.y() >= overview().top() - spacing / 2);
    return whole ? part * m_edit.total() : m_from + part * m_span;
}

std::optional<Timeline::Edge> Timeline::edgeAt(QPointF point) const
{
    if (!m_selection || !detail().contains(point) || point.y() < rulerHeight)
        return {};
    const double a = std::abs(point.x() - x(timeOf(m_selection->from)));
    const double b = std::abs(point.x() - x(timeOf(m_selection->to)));
    if (std::min(a, b) > reach)
        return {};
    return a < b ? From : To;
}

QPoint Timeline::pointAt(double time) const { return QPointF(x(time), wave().center().y()).toPoint(); }

// ---- Mouse

void Timeline::showCursor(QPointF point)
{
    if (!m_ready || !m_busy.isEmpty())
        return;
    setCursor(grip().contains(point)        ? Qt::OpenHandCursor
              : edgeAt(point)               ? Qt::SizeHorCursor
              : overview().contains(point)  ? Qt::PointingHandCursor
                                            : Qt::IBeamCursor);
}

void Timeline::mousePressEvent(QMouseEvent *e)
{
    if (!m_ready || !m_busy.isEmpty() || e->button() != Qt::LeftButton)
        return;
    m_pointer = m_pressed = e->position();
    m_before = m_playhead;
    if (grip().contains(m_pressed)) {
        // What is moved needs a place where the picture can begin.
        int from = m_selection->from;
        if (!m_edit.bounds()[from].start) {
            from = m_edit.nearestStart(timeOf(from));
            if (from >= m_selection->to)
                from = m_edit.step(from, -1, true);
            emit hint(tr("To be moved, the piece has to start at a ▲ mark, so it was adjusted to the nearest one."));
            setSelection(Selection{from, m_selection->to});
        }
        m_drag = Drag::Move;
        m_scroll.start();
        setCursor(Qt::ClosedHandCursor);
    } else if (overview().contains(m_pressed)) {
        m_drag = Drag::Overview;
        dragTo(m_pressed);
    } else if (const auto edge = edgeAt(m_pressed)) {
        m_drag = Drag::Resize;
        m_dragEdge = *edge;
        m_scroll.start();
    } else {
        m_drag = Drag::Seek;
        m_pressedTime = timeAt(m_pressed);
        // The flag itself leads exactly to its frame.
        for (const int flag : m_flagBounds) {
            if (m_pressed.y() < rulerHeight && std::abs(m_pressed.x() - x(timeOf(flag)) - 4) < 8)
                m_pressedTime = timeOf(flag);
        }
    }
    update();
}

void Timeline::mouseMoveEvent(QMouseEvent *e)
{
    m_pointer = e->position();
    if (m_drag == Drag::None)
        showCursor(m_pointer);
    else
        dragTo(m_pointer);
}

void Timeline::dragTo(QPointF point)
{
    double time = timeAt(point);
    switch (m_drag) {
    case Drag::None:
        return;
    case Drag::Overview:
        emit seekRequested(time);
        setView(time - m_span / 2, m_span);
        return;
    case Drag::Move: {
        const int target = m_edit.nearestStart(snap(time) ? timeOf(*m_snapped) : time);
        const bool outside = target < m_selection->from || target > m_selection->to;
        const auto before = std::exchange(m_target, outside ? std::optional(target) : std::nullopt);
        if (m_target && m_target != before) {
            m_previewed = true;
            emit targetChanged(target);
        }
        update();
        return;
    }
    case Drag::Seek:
        if (std::abs(point.x() - m_pressed.x()) < 5)
            return;
        // A new selection: the press is one edge and the pointer drags the other.
        m_drag = Drag::Select;
        if (snap(m_pressedTime))
            m_pressedTime = timeOf(*m_snapped);
        m_scroll.start();
        [[fallthrough]];
    case Drag::Select:
        if (snap(time))
            time = timeOf(*m_snapped);
        m_selection = Selection{std::min(m_edit.nearest(std::min(time, m_pressedTime)), int(m_edit.bounds().size()) - 2), int(m_edit.bounds().size()) - 1};
        m_dragEdge = time < m_pressedTime ? From : To;
        setEdge(To, std::max(time, m_pressedTime));
        break;
    case Drag::Resize:
        setEdge(m_dragEdge, snap(time) ? timeOf(*m_snapped) : time);
        break;
    }
    emit edgeMoved(m_dragEdge);
}

void Timeline::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const Drag was = m_drag;
    const std::optional<int> target = m_target;
    if (target)
        m_previewed = false; // it stays there
    cancelDrag();
    showCursor(e->position());
    if (was == Drag::Seek)
        emit seekRequested(m_pressedTime);
    else if (was == Drag::Move && target)
        emit moveRequested(*target);
}

void Timeline::wheelEvent(QWheelEvent *e)
{
    if (!m_ready)
        return;
    const QPointF moved = e->pixelDelta().isNull() ? QPointF(e->angleDelta()) : QPointF(e->pixelDelta()) * 2;
    if (e->modifiers() & Qt::ControlModifier)
        zoom(std::pow(0.998, moved.y()), m_from + e->position().x() / width() * m_span);
    else
        setView(m_from - (moved.y() + moved.x()) / 800 * m_span, m_span);
    e->accept();
}

// ---- Drawing

void Timeline::paintWave(QPainter &p, const QRectF &area, double from, double span, QPixmap &cache, QString &cacheKey)
{
    const double ratio = devicePixelRatio();
    const QSize size = (area.size() * ratio).toSize();
    const QString key = u"%1 %2 %3 %4 %5"_s.arg(m_version).arg(from, 0, 'f', 6).arg(span, 0, 'f', 6).arg(size.width()).arg(size.height());
    if (key != cacheKey) {
        cacheKey = key;
        cache = QPixmap(size);
        cache.fill(Qt::transparent);
        QPainter g(&cache);
        for (int px = 0; px < size.width(); ++px) {
            const double t = from + px * span / size.width();
            const double h = std::max(1.0, m_edit.loudness(t, t + span / size.width()) * (size.height() - 6));
            g.fillRect(QRectF(px, (size.height() - h) / 2, 1, h), theme::sound);
        }
        cache.setDevicePixelRatio(ratio);
    }
    p.drawPixmap(area.topLeft(), cache);
}

void Timeline::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF top = detail(), sound = wave(), whole = overview();
    for (const QRectF &area : {top, whole}) {
        p.setPen(Qt::NoPen);
        p.setBrush(theme::panel);
        p.drawRoundedRect(area, 7, 7);
    }
    const auto spinner = [&](const QRectF &area) {
        const double w = fontMetrics().horizontalAdvance(m_busy);
        const QPointF at(area.center().x() - w / 2 - 20, area.center().y());
        p.setPen(QPen(theme::line, 3));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(at, 9, 9);
        p.setPen(QPen(theme::blue, 3, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(QRectF(at.x() - 9, at.y() - 9, 18, 18), -m_angle * 16, 100 * 16);
        p.setPen(theme::text);
        p.drawText(QRectF(area.center().x() - w / 2 + 2, area.top(), w + 20, area.height()), Qt::AlignVCenter, m_busy);
    };
    if (!m_ready) {
        if (!m_busy.isEmpty())
            spinner(top);
        return;
    }

    p.save();
    QPainterPath shape;
    shape.addRoundedRect(top, 7, 7);
    shape.addRoundedRect(whole, 7, 7);
    p.setClipPath(shape);
    paintWave(p, sound, m_from, m_span, m_detailCache, m_detailKey);
    paintWave(p, whole.adjusted(0, 3, 0, -3), 0, m_edit.total(), m_overviewCache, m_overviewKey);
    const auto wholeX = [&](double time) { return time / m_edit.total() * width(); };

    // Ruler.
    double step = 3600;
    for (double s : {0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0, 120.0, 300.0, 600.0, 1800.0}) {
        if (s / m_span * width() > 75) {
            step = s;
            break;
        }
    }
    for (double t = std::ceil(m_from / step) * step; t < m_from + m_span; t += step) {
        p.fillRect(QRectF(x(t), 0, 1, rulerHeight - 6), theme::line);
        p.setPen(theme::quiet);
        p.drawText(QRectF(x(t) + 5, 0, 90, rulerHeight - 6), Qt::AlignVCenter, clockText(t, step < 1 ? 1 : 0));
    }

    const bool moving = m_drag == Drag::Move;
    if (m_selection) {
        QColor tint = moving ? theme::blue : theme::red;
        tint.setAlpha(90);
        const double a = timeOf(m_selection->from), b = timeOf(m_selection->to);
        p.fillRect(QRectF(x(a), rulerHeight, std::max(2.0, x(b) - x(a)), top.height() - rulerHeight), tint);
        p.fillRect(QRectF(wholeX(a), whole.top(), std::max(2.0, wholeX(b) - wholeX(a)), whole.height()), tint);
    }
    // Where the picture can resume, unless that is anywhere.
    if (!m_exact) {
        p.setPen(Qt::NoPen);
        p.setBrush(theme::amber);
        double last = -99;
        for (int i = m_edit.nearestStart(m_from); i < int(m_edit.bounds().size()) && timeOf(i) <= m_from + m_span;) {
            const double at = x(timeOf(i));
            if (at - last >= 7) {
                last = at;
                p.drawPolygon(QPolygonF({{at, top.bottom() - 12}, {at - 5, top.bottom() - 2}, {at + 5, top.bottom() - 2}}));
            }
            const int next = m_edit.step(i, 1, true);
            if (next == i)
                break;
            i = next;
        }
    }
    // Where two pieces meet.
    for (double join : m_edit.joins()) {
        p.fillRect(QRectF(x(join) - 1, rulerHeight, 2, top.height() - rulerHeight), theme::green);
        p.fillRect(QRectF(wholeX(join) - 0.5, whole.top(), 1, whole.height()), theme::green);
    }

    for (const int flag : m_flagBounds) {
        const bool active = m_snapped == flag;
        const double at = x(timeOf(flag)), w = active ? 3 : 1.5;
        p.fillRect(QRectF(at - w / 2, 0, w, top.height()), theme::purple);
        p.fillRect(QRectF(wholeX(timeOf(flag)) - w / 2, whole.top(), w, whole.height()), theme::purple);
        p.setPen(Qt::NoPen);
        p.setBrush(theme::purple);
        p.drawPolygon(QPolygonF({{at, 1}, {at + 13, 7}, {at, 13}}));
        const double small = wholeX(timeOf(flag));
        p.drawPolygon(QPolygonF({{small, whole.top()}, {small + 9, whole.top() + 4.5}, {small, whole.top() + 9}}));
    }

    if (m_selection && !moving) {
        p.setPen(Qt::NoPen);
        p.setBrush(theme::red);
        for (const int edge : {m_selection->from, m_selection->to}) {
            const double at = x(timeOf(edge));
            p.fillRect(QRectF(at - 1, rulerHeight, 3, top.height() - rulerHeight), theme::red);
            p.drawRoundedRect(QRectF(at - 6, sound.center().y() - 16, 13, 32), 5, 5);
        }
    }

    // The part of the whole that is seen close up.
    p.setPen(QPen(theme::text, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(wholeX(m_from) + 1, whole.top() + 1, std::max(5.0, m_span / m_edit.total() * width() - 2), whole.height() - 2), 5, 5);
    p.fillRect(QRectF(x(m_playhead) - 1, 0, 2, top.height()), Qt::white);
    p.fillRect(QRectF(wholeX(m_playhead) - 1, whole.top(), 2, whole.height()), Qt::white);

    if (m_selection && !grip().isEmpty()) {
        QRectF pill = grip();
        const QString text = moving && m_target ? tr("Drop at %1").arg(clockText(timeOf(*m_target))) : tr("Drag to move");
        if (moving) {
            if (m_target) {
                const bool onFlag = m_snapped && std::ranges::count(m_flagBounds, *m_snapped) > 0;
                const QColor color = onFlag ? theme::purple : theme::blue;
                p.fillRect(QRectF(x(timeOf(*m_target)) - 2, 0, 4, top.height()), color);
                p.fillRect(QRectF(wholeX(timeOf(*m_target)) - 2, whole.top(), 4, whole.height()), color);
            }
            pill.setWidth(fontMetrics().horizontalAdvance(text) + 44);
            pill.moveCenter({std::clamp(m_pointer.x(), pill.width() / 2, width() - pill.width() / 2), std::clamp(m_pointer.y(), pill.height() / 2, height() - pill.height() / 2)});
        }
        p.setPen(Qt::NoPen);
        p.setBrush(theme::blue);
        p.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
        p.setBrush(theme::onBlue);
        for (int i = 0; i < 6; ++i)
            p.drawEllipse(QPointF(pill.left() + 13 + 5 * (i % 2), pill.center().y() - 5 + 5 * (i / 2)), 1.4, 1.4);
        p.setPen(theme::onBlue);
        p.drawText(pill.adjusted(27, 0, -8, 0), Qt::AlignVCenter, text);
    }
    if (!m_busy.isEmpty()) {
        p.fillRect(rect(), QColor(0, 0, 0, 150));
        spinner(top);
    }
    p.restore();
}
