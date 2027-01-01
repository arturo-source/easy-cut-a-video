#pragma once

#include "player.h"
#include "project.h"
#include "timeline.h"

#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QStackedWidget>
#include <functional>
#include <memory>
#include <thread>

class Window : public QMainWindow
{
    Q_OBJECT

public:
    Window();
    ~Window() override;

    void open(const QString &path);

    // For the tests.
    Player *player() const { return m_player; }
    Timeline *timeline() const { return m_timeline; }
    const Edit &edit() const { return m_edit; }
    bool isBusy() const { return m_busy; }
    bool isChanged() const { return m_project && m_edit.pieces() != m_savedPieces; }
    QString savedPath() const { return m_savedPath; }

protected:
    void keyPressEvent(QKeyEvent *) override;
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    // What undo goes back to.
    struct Step {
        Pieces pieces;
        std::optional<Selection> selection;
    };

    QWidget *makeStart();
    QWidget *makeEditor();
    QWidget *makeTransport();
    QWidget *makeActions();

    void choose();
    bool mayLeave();
    void showProject();
    // Runs `work` in another thread and then, back in this one, `done` or `failed`.
    void during(const QString &text, std::function<void()> work, std::function<void()> done, std::function<void()> failed = {});
    // Writes the result of `pieces`, and shows it from a little before `lookAt`.
    void apply(const Pieces &pieces, double lookAt, bool play, std::function<void()> done);
    void removeSelection();
    void moveSelection(int target);
    void goBack(std::vector<Step> &from, std::vector<Step> &to);
    bool save();

    void play();
    void toggle();
    void playSelection();
    void showTarget(int target);
    void showEdge(Timeline::Edge edge);
    void setSpeed(double speed);
    void playerMoved();
    void toast(const QString &text, bool bad = false);
    void refresh();

    QStackedWidget *m_pages;
    QWidget *m_start;
    QWidget *m_editor;
    Player *m_player;
    Timeline *m_timeline;
    QLabel *m_name, *m_notice, *m_clock, *m_from, *m_to, *m_length, *m_hint, *m_toast;
    QPushButton *m_another, *m_undo, *m_redo, *m_save, *m_play, *m_mark;
    QWidget *m_noSelection, *m_withSelection;
    std::vector<std::pair<double, QPushButton *>> m_speeds;
    QTimer m_toastTimer;

    std::unique_ptr<Project> m_project;
    Edit m_edit;
    Pieces m_savedPieces;
    QString m_savedPath;
    std::vector<Step> m_done, m_undone;
    std::optional<double> m_stopAt; // pause here, when only the selection is watched
    bool m_busy = false;
    std::thread m_worker;
};
