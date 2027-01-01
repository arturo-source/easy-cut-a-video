#include "window.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QShortcut>
#include <QStandardPaths>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace {

QPushButton *button(const QString &text, const QString &look = {}, const QString &tip = {})
{
    auto *b = new QPushButton(text);
    b->setProperty("look", look);
    b->setToolTip(tip);
    // Buttons don't take the keyboard, so the space bar always plays and pauses.
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

QLabel *label(const QString &name, const QString &text = {})
{
    auto *l = new QLabel(text);
    l->setObjectName(name);
    return l;
}

QHBoxLayout *row(QWidget *parent = nullptr)
{
    auto *r = new QHBoxLayout(parent);
    r->setContentsMargins(0, 0, 0, 0);
    r->setSpacing(8);
    return r;
}

QString speedTip(double speed)
{
    const QString text = QObject::tr("Only how fast you watch it. The saved video doesn't change");
    return speed == 1 || speed == 2 ? QObject::tr("%1 key. %2").arg(speed).arg(text) : text;
}

QString keyText(QKeySequence::StandardKey key) { return QKeySequence(key).toString(QKeySequence::NativeText); }

} // namespace

Window::Window()
{
    setWindowTitle(u"Easy Cut"_s);
    setAcceptDrops(true);
    resize(1180, 780);
    m_pages = new QStackedWidget;
    m_pages->addWidget(m_start = makeStart());
    m_pages->addWidget(m_editor = makeEditor());
    setCentralWidget(m_pages);

    m_toast = label(u"toast"_s);
    m_toast->setParent(this);
    m_toast->setWordWrap(true);
    m_toast->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_toast->hide();
    m_toastTimer.setSingleShot(true);
    connect(&m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);

    const auto shortcut = [this](const QKeySequence &keys, auto action) { connect(new QShortcut(keys, this), &QShortcut::activated, this, action); };
    shortcut(QKeySequence::Open, [this] { choose(); });
    shortcut(QKeySequence::Save, [this] { m_save->click(); });
    shortcut(QKeySequence::Undo, [this] { m_undo->click(); });
    shortcut(Qt::CTRL | Qt::SHIFT | Qt::Key_Z, [this] { m_redo->click(); });
    shortcut(Qt::CTRL | Qt::Key_Y, [this] { m_redo->click(); });
    shortcut(QKeySequence::Quit, [this] { close(); });
    setSpeed(1);
    refresh();
}

Window::~Window()
{
    if (m_worker.joinable()) {
        if (m_busy)
            stopWorking();
        m_worker.join();
    }
    // The player lets go of the result before the project removes it.
    delete m_player;
}

// ---- Layout

QWidget *Window::makeStart()
{
    auto *page = new QWidget;
    page->setObjectName("start");
    auto *column = new QVBoxLayout(page);
    column->setSpacing(14);
    auto *logo = new QLabel;
    logo->setPixmap(QIcon(u":/icon.svg"_s).pixmap(QSize(96, 96), devicePixelRatio()));
    auto *open = button(tr("Open a video"), u"main"_s, keyText(QKeySequence::Open));
    open->setObjectName("open");
    connect(open, &QPushButton::clicked, this, &Window::choose);
    column->addStretch();
    for (QWidget *w : std::initializer_list<QWidget *>{logo, label(u"title"_s, u"Easy Cut"_s), label(u"subtitle"_s, tr("Cut a piece out of a finished video and leave the rest untouched.")), open, label(u"drop"_s, tr("or drop it here"))})
        column->addWidget(w, 0, Qt::AlignHCenter);
    column->addStretch();
    return page;
}

QWidget *Window::makeEditor()
{
    auto *page = new QWidget;
    page->setObjectName("editor");
    auto *column = new QVBoxLayout(page);
    column->setContentsMargins(14, 12, 14, 12);
    column->setSpacing(10);

    auto *header = row();
    header->addWidget(m_another = button(tr("Open another"), {}, keyText(QKeySequence::Open)));
    header->addWidget(m_name = label(u"name"_s), 1, Qt::AlignCenter);
    header->addWidget(m_undo = button(tr("Undo"), {}, keyText(QKeySequence::Undo)));
    header->addWidget(m_redo = button(tr("Redo"), {}, keyText(QKeySequence::Redo)));
    header->addWidget(m_save = button(tr("Save video"), u"main"_s, keyText(QKeySequence::Save)));
    connect(m_another, &QPushButton::clicked, this, &Window::choose);
    connect(m_undo, &QPushButton::clicked, this, [this] { goBack(m_done, m_undone); });
    connect(m_redo, &QPushButton::clicked, this, [this] { goBack(m_undone, m_done); });
    connect(m_save, &QPushButton::clicked, this, &Window::save);
    column->addLayout(header);

    m_notice = label(u"notice"_s);
    m_notice->setWordWrap(true);
    column->addWidget(m_notice);

    m_player = new Player;
    connect(m_player, &Player::timeChanged, this, &Window::playerMoved);
    connect(m_player, &Player::pausedChanged, this, &Window::refresh);
    connect(m_player, &Player::clicked, this, &Window::toggle);
    connect(m_player, &Player::opened, this, [this] {
        if (m_project && !m_busy)
            m_project->forgetOld();
    });
    connect(m_player, &Player::failed, this, [this](const QString &why) {
        if (m_project && !m_busy)
            toast(tr("The video could not be played: %1").arg(why), true);
    });
    column->addWidget(m_player, 1);
    column->addWidget(makeTransport());

    m_timeline = new Timeline;
    connect(m_timeline, &Timeline::seekRequested, this, [this](double time) {
        m_stopAt.reset();
        m_player->seek(m_edit.frameAt(time));
    });
    connect(m_timeline, &Timeline::selectionChanged, this, &Window::refresh);
    connect(m_timeline, &Timeline::edgeMoved, this, &Window::showEdge);
    connect(m_timeline, &Timeline::moveRequested, this, &Window::moveSelection);
    connect(m_timeline, &Timeline::targetChanged, this, &Window::showTarget);
    connect(m_player, &Player::pausedChanged, this, &Window::playerMoved);
    connect(m_timeline, &Timeline::flagsChanged, this, &Window::playerMoved);
    column->addWidget(m_timeline);
    column->addWidget(makeActions());
    m_hint = label(u"hint"_s);
    connect(m_timeline, &Timeline::hint, m_hint, &QLabel::setText);
    column->addWidget(m_hint);
    return page;
}

QWidget *Window::makeTransport()
{
    auto *bar = new QWidget;
    auto *r = row(bar);
    r->addWidget(m_play = button({}, {}, tr("Space")));
    m_play->setMinimumWidth(120);
    connect(m_play, &QPushButton::clicked, this, &Window::toggle);
    r->addWidget(m_clock = label(u"clock"_s));
    r->addSpacing(12);
    r->addWidget(m_mark = button(tr("Mark"), {}, tr("M key. Pieces dragged near a mark go exactly there")));
    m_mark->setMinimumWidth(120);
    connect(m_mark, &QPushButton::clicked, this, [this] { m_timeline->toggleFlag(m_player->time()); });
    r->addStretch();
    r->addWidget(label(u"watchAt"_s, tr("Watch at")));
    for (const auto &[speed, text] : {std::pair(1.0, u"×1"_s), std::pair(1.5, u"×1.5"_s), std::pair(2.0, u"×2"_s)}) {
        auto *b = button(text, u"small"_s, speedTip(speed));
        b->setCheckable(true);
        connect(b, &QPushButton::clicked, this, [this, speed = speed] { setSpeed(speed); });
        m_speeds.emplace_back(speed, b);
        r->addWidget(b);
    }
    r->addSpacing(12);
    auto *out = button(u"−"_s, u"small"_s, tr("See more time (Ctrl+wheel down)"));
    auto *in = button(u"+"_s, u"small"_s, tr("See more detail (Ctrl+wheel up)"));
    connect(out, &QPushButton::clicked, this, [this] { m_timeline->zoom(2); });
    connect(in, &QPushButton::clicked, this, [this] { m_timeline->zoom(0.5); });
    r->addWidget(label(u"watchAt"_s, tr("Zoom")));
    r->addWidget(out);
    r->addWidget(in);
    return bar;
}

QWidget *Window::makeActions()
{
    m_noSelection = new QWidget;
    auto *r = row(m_noSelection);
    r->addWidget(new QLabel(tr("Drag over the sound to select a piece, or use these buttons while you watch:")));
    auto *from = button(tr("Starts here"), {}, tr("I key"));
    auto *to = button(tr("Ends here"), {}, tr("O key"));
    connect(from, &QPushButton::clicked, this, [this] { m_timeline->setEdge(Timeline::From, m_player->time()); });
    connect(to, &QPushButton::clicked, this, [this] { m_timeline->setEdge(Timeline::To, m_player->time()); });
    r->addWidget(from);
    r->addWidget(to);
    r->addStretch();

    m_withSelection = new QWidget;
    r = row(m_withSelection);
    const auto edge = [&](const QString &text, Timeline::Edge e, QLabel *&time, const QString &name) {
        auto *before = button(u"◀"_s, u"small"_s, tr("A bit earlier"));
        auto *after = button(u"▶"_s, u"small"_s, tr("A bit later"));
        before->setObjectName(name + u"Before"_s);
        after->setObjectName(name + u"After"_s);
        for (QPushButton *b : {before, after})
            b->setAutoRepeat(true);
        connect(before, &QPushButton::clicked, this, [this, e] { m_timeline->nudge(e, -1); });
        connect(after, &QPushButton::clicked, this, [this, e] { m_timeline->nudge(e, 1); });
        r->addWidget(new QLabel(text));
        r->addWidget(before);
        r->addWidget(time = label(name));
        r->addWidget(after);
        r->addSpacing(8);
    };
    edge(tr("Starts"), Timeline::From, m_from, u"from"_s);
    edge(tr("Ends"), Timeline::To, m_to, u"to"_s);
    r->addWidget(m_length = label(u"length"_s));
    r->addStretch();
    auto *watch = button(tr("Watch piece"), {}, tr("Plays only what is selected"));
    auto *remove = button(tr("Remove piece"), u"danger"_s, tr("Delete key"));
    remove->setObjectName("remove");
    auto *cancel = button(tr("Cancel"), {}, tr("Esc"));
    connect(watch, &QPushButton::clicked, this, &Window::playSelection);
    connect(remove, &QPushButton::clicked, this, &Window::removeSelection);
    connect(cancel, &QPushButton::clicked, this, [this] { m_timeline->setSelection({}); });
    for (QPushButton *b : {watch, remove, cancel})
        r->addWidget(b);

    auto *both = new QWidget;
    auto *column = new QVBoxLayout(both);
    column->setContentsMargins(0, 0, 0, 0);
    column->addWidget(m_noSelection);
    column->addWidget(m_withSelection);
    both->setFixedHeight(40);
    return both;
}

// ---- Opening

void Window::choose()
{
    if (m_busy || !mayLeave())
        return;
    const QString folder = m_project ? QFileInfo(m_project->source.path).path() : QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose the video"), folder, tr("Videos") + u" (*.mp4 *.mov *.m4v *.mkv *.webm *.MP4 *.MOV *.M4V *.MKV)"_s);
    if (!path.isEmpty())
        open(path);
}

// Whether the current changes are saved or not wanted.
bool Window::mayLeave()
{
    if (!isChanged())
        return true;
    const auto answer = QMessageBox::question(this, u"Easy Cut"_s, tr("Do you want to save the changes you made?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save());
}

void Window::open(const QString &path)
{
    if (m_busy)
        return;
    m_stopAt.reset();
    m_name->setText(QFileInfo(path).fileName());
    m_notice->hide();
    m_timeline->setEdit({}, true);
    m_pages->setCurrentWidget(m_editor);
    // It can be watched while the sound is being read.
    if (QFileInfo(path).isFile())
        m_player->open(path, 0, 0, false);

    auto fresh = std::make_shared<std::unique_ptr<Project>>();
    during(tr("Reading the sound…"), [fresh, path] { *fresh = std::make_unique<Project>(path); },
           [this, fresh] {
               m_project = std::move(*fresh);
               m_player->setStart(m_project->playerStart());
               m_edit = Edit(m_project->source, {{0, int(m_project->source.marks.size()) - 1}});
               m_savedPieces = m_edit.pieces();
               m_savedPath.clear();
               m_done.clear();
               m_undone.clear();
               showProject();
           },
           [this] {
               if (m_project) {
                   m_player->open(m_project->current(), m_project->playerStart(), 0, false);
                   showProject();
               } else {
                   m_player->close();
                   m_pages->setCurrentWidget(m_start);
               }
           });
}

void Window::showProject()
{
    const Source &s = m_project->source;
    m_name->setText(QFileInfo(s.path).fileName());
    setWindowTitle(QFileInfo(s.path).fileName() + u" — Easy Cut"_s);
    m_timeline->setEdit(m_edit, s.exact);

    const auto starts = std::ranges::count(s.marks, true, &Mark::start);
    const double gap = m_edit.total() / double(starts);
    QString notice;
    if (!s.exact && starts < 2 && m_edit.total() > 2)
        notice = tr("This video was exported with no points where the picture can resume, so only its end can be removed. Ask for an export with a keyframe every second and closed GOPs.");
    else if (!s.exact)
        notice = tr("In this kind of video the picture can only resume at the ▲ marks, every %1 s on average. To cut at any frame, ask for an MP4 with H.264 video.").arg(gap, 0, 'f', 1);
    m_notice->setText(notice);
    m_notice->setVisible(!notice.isEmpty());
    playerMoved();
    refresh();
}

// ---- Changes

void Window::during(const QString &text, std::function<void()> work, std::function<void()> done, std::function<void()> failed)
{
    m_busy = true;
    m_toast->hide();
    m_hint->clear();
    m_timeline->setBusy(text);
    refresh();
    if (m_worker.joinable())
        m_worker.join();
    m_worker = std::thread([=, this] {
        QString problem;
        try {
            work();
        } catch (const std::exception &e) {
            problem = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [=, this] {
            m_busy = false;
            m_timeline->setBusy({});
            if (problem.isEmpty()) {
                done();
            } else {
                if (failed)
                    failed();
                toast(problem, true);
            }
            refresh();
        }, Qt::QueuedConnection);
    });
}

void Window::apply(const Pieces &pieces, double lookAt, bool play, std::function<void()> done)
{
    m_player->setPaused(true);
    m_stopAt.reset();
    during(tr("Preparing the result…"), [this, pieces] { m_project->build(pieces); },
           [=, this] {
               m_edit = Edit(m_project->source, pieces);
               m_timeline->setEdit(m_edit, m_project->source.exact);
               const double at = m_edit.frameAt(std::clamp(lookAt - 2, 0.0, m_edit.total()));
               m_player->open(m_project->current(), m_project->playerStart(), at, play);
               m_timeline->reveal(at);
               done();
           });
}

void Window::removeSelection()
{
    if (m_busy || !m_timeline->selection())
        return;
    const Selection s = *m_timeline->selection();
    const Pieces rest = m_edit.removed(s.from, s.to);
    if (rest.empty())
        return toast(tr("You can't remove the whole video."), true);
    const double at = m_edit.bounds()[s.from].time;
    const Step before{m_edit.pieces(), s};
    const bool inside = s.from > 0 && s.to + 1 < int(m_edit.bounds().size());
    apply(rest, at, true, [=, this] {
        m_done.push_back(before);
        m_undone.clear();
        toast(inside ? tr("Removed. Watch how the cut looks. If you don't like it, press Undo.") : tr("Removed."));
    });
}

void Window::moveSelection(int target)
{
    if (m_busy || !m_timeline->selection())
        return;
    const Selection s = *m_timeline->selection();
    const Step before{m_edit.pieces(), s};
    const double length = m_edit.bounds()[s.to].time - m_edit.bounds()[s.from].time;
    const double at = m_edit.bounds()[target].time - (target > s.from ? length : 0);
    apply(m_edit.moved(s.from, s.to, target), at, true, [=, this] {
        m_done.push_back(before);
        m_undone.clear();
        toast(tr("Moved. Watch how it looks. If you don't like it, press Undo."));
    });
}

void Window::goBack(std::vector<Step> &from, std::vector<Step> &to)
{
    if (m_busy || from.empty())
        return;
    const Step step = from.back();
    const Step here{m_edit.pieces(), m_timeline->selection()};
    // The same pieces have the same bounds as they had then.
    const Edit then(m_project->source, step.pieces);
    const double at = step.selection ? then.bounds()[step.selection->from].time : m_player->time();
    apply(step.pieces, at, false, [=, this, &from, &to] {
        from.pop_back();
        to.push_back(here);
        m_timeline->setSelection(step.selection);
        if (step.selection)
            m_timeline->reveal(at);
    });
}

bool Window::save()
{
    if (m_busy || !isChanged())
        return false;
    try {
        m_savedPath = m_project->save();
    } catch (const Problem &) {
        // Windows may not rename a file that is being played.
        const double time = m_player->time();
        m_player->close();
        try {
            m_savedPath = m_project->save();
        } catch (const Problem &p) {
            m_player->open(m_project->current(), m_project->playerStart(), time, false);
            toast(p.message(), true);
            return false;
        }
        m_player->open(m_project->current(), m_project->playerStart(), time, false);
    }
    m_savedPieces = m_edit.pieces();
    toast(tr("Saved as “%1”, beside the original.").arg(QFileInfo(m_savedPath).fileName()));
    refresh();
    return true;
}

// ---- Watching

void Window::play()
{
    if (m_project && m_player->time() >= m_edit.frameBefore(m_edit.total()) - 0.001)
        m_player->seek(0);
    m_player->setPaused(false);
}

void Window::toggle()
{
    m_stopAt.reset();
    if (m_player->isPaused())
        play();
    else
        m_player->setPaused(true);
}

void Window::playSelection()
{
    if (!m_timeline->selection())
        return;
    const Selection s = *m_timeline->selection();
    m_player->seek(m_edit.bounds()[s.from].time);
    m_stopAt = m_edit.bounds()[s.to].time;
    m_player->setPaused(false);
}

// Shows the frame on the side of the edge that stays: the last one before the selection or the
// first one after it.
void Window::showEdge(Timeline::Edge edge)
{
    m_stopAt.reset();
    m_player->setPaused(true);
    const Selection s = *m_timeline->selection();
    m_player->seek(edge == Timeline::From ? m_edit.frameBefore(m_edit.bounds()[s.from].time) : m_edit.frameAt(m_edit.bounds()[s.to].time));
}

// Shows the last frame before the place where the piece would go.
void Window::showTarget(int target)
{
    m_stopAt.reset();
    m_player->setPaused(true);
    m_player->seek(m_edit.frameBefore(m_edit.bounds()[target].time));
}

void Window::setSpeed(double speed)
{
    m_player->setSpeed(speed);
    for (const auto &[value, b] : m_speeds)
        b->setChecked(value == speed);
}

void Window::playerMoved()
{
    const double time = m_player->time();
    if (m_stopAt && time >= *m_stopAt - 0.001) {
        m_stopAt.reset();
        m_player->setPaused(true);
    }
    m_timeline->setPlayhead(time, !m_player->isPaused());
    m_mark->setText(m_player->isPaused() && m_timeline->hasFlag(time) ? tr("Remove mark") : tr("Mark"));
    m_clock->setText(m_project && !m_busy ? tr("%1 of %2").arg(clockText(time), clockText(m_edit.total())) : clockText(time));
}

// ---- The rest

void Window::toast(const QString &text, bool bad)
{
    m_toast->setText(text);
    m_toast->setProperty("bad", bad);
    m_toast->setStyle(style()); // the colour depends on the property
    const int widest = std::min(720, width() - 40);
    const int w = std::min(widest, m_toast->fontMetrics().horizontalAdvance(text) + 44);
    m_toast->resize(w, m_toast->heightForWidth(w));
    m_toast->move((width() - w) / 2, 66);
    m_toast->show();
    m_toast->raise();
    m_toastTimer.start(bad ? 12000 : 7000);
}

void Window::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    m_toast->move((width() - m_toast->width()) / 2, 66);
}

void Window::refresh()
{
    const bool ready = m_project && !m_busy;
    m_mark->setEnabled(ready);
    m_play->setText(m_player->isPaused() ? tr("▶  Play") : tr("❚❚  Pause"));
    m_another->setEnabled(!m_busy);
    m_undo->setEnabled(ready && !m_done.empty());
    m_redo->setEnabled(ready && !m_undone.empty());
    m_save->setEnabled(ready && isChanged());
    const auto &selection = m_timeline->selection();
    m_noSelection->setVisible(!selection);
    m_noSelection->setEnabled(ready);
    m_withSelection->setVisible(selection.has_value());
    m_withSelection->setEnabled(ready);
    if (selection) {
        const double from = m_edit.bounds()[selection->from].time;
        const double to = m_edit.bounds()[selection->to].time;
        m_from->setText(clockText(from));
        m_to->setText(clockText(to));
        m_length->setText(tr("(%1 seconds)").arg(to - from, 0, 'f', 1));
    }
}

void Window::keyPressEvent(QKeyEvent *e)
{
    if (m_pages->currentWidget() != m_editor || e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return QMainWindow::keyPressEvent(e);
    const auto go = [this](double time) {
        m_stopAt.reset();
        m_player->setPaused(true);
        m_player->seek(time);
        m_timeline->reveal(time);
    };
    const bool ready = m_project && !m_busy;
    const bool far = e->modifiers() & Qt::ShiftModifier;
    const double time = m_player->time();
    switch (e->key()) {
    case Qt::Key_Space:
        if (!e->isAutoRepeat())
            toggle();
        break;
    case Qt::Key_Left:
        if (ready)
            go(far ? m_edit.frameAt(std::max(0.0, time - 1)) : m_edit.frameBefore(time));
        break;
    case Qt::Key_Right:
        if (ready)
            go(far ? m_edit.frameAt(std::min(m_edit.total(), time + 1)) : m_edit.frameAfter(time));
        break;
    case Qt::Key_I:
        m_timeline->setEdge(Timeline::From, time);
        break;
    case Qt::Key_O:
        m_timeline->setEdge(Timeline::To, time);
        break;
    case Qt::Key_M:
        m_timeline->toggleFlag(time);
        break;
    case Qt::Key_1:
        setSpeed(1);
        break;
    case Qt::Key_2:
        setSpeed(2);
        break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        removeSelection();
        break;
    case Qt::Key_Escape:
        if (!m_timeline->cancelDrag() && !m_busy)
            m_timeline->setSelection({});
        m_hint->clear();
        break;
    default:
        QMainWindow::keyPressEvent(e);
    }
}

void Window::closeEvent(QCloseEvent *e)
{
    e->setAccepted(m_busy || mayLeave());
}

void Window::dragEnterEvent(QDragEnterEvent *e)
{
    if (!m_busy && e->mimeData()->urls().size() == 1 && e->mimeData()->urls().first().isLocalFile())
        e->acceptProposedAction();
}

void Window::dropEvent(QDropEvent *e)
{
    const QString path = e->mimeData()->urls().first().toLocalFile();
    e->acceptProposedAction();
    // The other window waits until this returns, so questions come later.
    QTimer::singleShot(0, this, [this, path] {
        if (!m_busy && mayLeave())
            open(path);
    });
}
