// The sound of the result, close up and as a whole. Here the person goes to a moment, selects a
// piece and drags it somewhere else.
#pragma once

#include "edit.h"

#include <QPixmap>
#include <QTimer>
#include <QWidget>
#include <optional>

// Two positions in Edit::bounds().
struct Selection {
    int from;
    int to;
    bool operator==(const Selection &) const = default;
};

class Timeline : public QWidget
{
    Q_OBJECT

public:
    enum Edge { From, To };

    explicit Timeline(QWidget *parent = nullptr);

    // `exact` says whether any frame can be an edge; if not, the possible places are drawn.
    void setEdit(const Edit &edit, bool exact);
    void setPlayhead(double time, bool follow);
    // While `text` is not empty it is shown and nothing can be done.
    void setBusy(const QString &text);

    const std::optional<Selection> &selection() const { return m_selection; }
    void setSelection(std::optional<Selection> selection);
    // Puts an edge as close to `time` as the video allows, selecting from or up to there if
    // nothing was selected.
    void setEdge(Edge edge, double time);
    void nudge(Edge edge, int steps);

    // Flags are places that the person marks to drop or cut there exactly. They stay with their
    // frame whatever is done with the pieces. This puts one at `time`, or takes away the one there.
    void toggleFlag(double time);
    bool hasFlag(double time) const;

    void reveal(double time);
    void zoom(double by, std::optional<double> around = {});
    // Gives up a drag. Returns whether there was one.
    bool cancelDrag();

    // Where things are, for the tests.
    QPoint pointAt(double time) const;
    QPoint gripCenter() const { return grip().center().toPoint(); }

signals:
    void seekRequested(double time);
    void selectionChanged();
    // The person is moving this edge and wants to see its frame.
    void edgeMoved(Timeline::Edge edge);
    // Drop the selection at this bound.
    void moveRequested(int target);
    // The selection is being dragged and would be dropped at this bound.
    void targetChanged(int target);
    void flagsChanged();
    void hint(const QString &text);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;

private:
    enum class Drag { None, Seek, Select, Resize, Move, Overview };

    QRectF detail() const;
    QRectF wave() const;
    QRectF overview() const;
    QRectF grip() const;
    double x(double time) const;
    double timeAt(QPointF point) const;
    std::optional<Edge> edgeAt(QPointF point) const;
    int flagBound(double time) const { return m_edit.nearestStart(time); }
    void placeFlags();
    // The bound of a flag, a join or where the video was, when `time` is a few pixels from it.
    std::optional<int> snap(double time);
    void setView(double from, double span);
    void dragTo(QPointF point);
    void showCursor(QPointF point);
    void paintWave(QPainter &p, const QRectF &area, double from, double span, QPixmap &cache, QString &cacheKey);
    double timeOf(int bound) const { return m_edit.bounds()[bound].time; }

    Edit m_edit;
    bool m_exact = true;
    bool m_ready = false;
    QString m_busy;
    int m_version = 0;
    double m_playhead = 0;
    double m_from = 0;
    double m_span = 20;
    std::optional<Selection> m_selection;

    Drag m_drag = Drag::None;
    QPointF m_pressed;
    double m_pressedTime = 0;
    Edge m_dragEdge = To;
    QPointF m_pointer;
    std::optional<int> m_target;
    std::optional<int> m_snapped; // the bound that attracts what is dragged
    bool m_previewed = false;
    double m_before = 0; // where the video was before the drag, which moves it

    std::vector<int> m_flags; // marks of the source
    std::vector<int> m_flagBounds; // where those that remain are now
    QTimer m_scroll; // while something is dragged past a side
    QTimer m_spin;
    int m_angle = 0;

    QPixmap m_detailCache, m_overviewCache;
    QString m_detailKey, m_overviewKey;
};

// "1:02:03.45"
QString clockText(double seconds, int decimals = 2);
