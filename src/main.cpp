// Easy Cut: remove or move a piece of a finished video without re-encoding the rest.
#include "theme.h"
#include "window.h"

#include <QApplication>
#include <QFile>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#endif
#include <clocale>
#include <iostream>
#include <string>

using namespace Qt::StringLiterals;

// Edits a video without a window, for the tests: reads one JSON request per line and answers each
// one with another line.
static int runScript(const QString &path)
{
    const auto answer = [](const QJsonObject &o) { std::cout << QJsonDocument(o).toJson(QJsonDocument::Compact).constData() << std::endl; };
    try {
        Project project(path);
        QJsonArray times, starts;
        for (size_t i = 0; i < project.source.marks.size(); ++i) {
            times.append(project.source.times[i]);
            if (project.source.marks[i].start)
                starts.append(int(i));
        }
        answer({{u"time"_s, times}, {u"keys"_s, starts}, {u"exact"_s, project.source.exact}});
        for (std::string line; std::getline(std::cin, line);) {
            try {
                const QJsonObject request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
                if (request.contains(u"save"_s)) {
                    answer({{u"path"_s, project.save()}});
                    continue;
                }
                Pieces pieces;
                for (const QJsonValue &p : request[u"build"_s].toArray())
                    pieces.push_back({p[0].toInt(-1), p[1].toInt(-1)});
                project.build(pieces);
                project.forgetOld();
                answer({{u"path"_s, project.current()}});
            } catch (const Problem &p) {
                answer({{u"error"_s, p.message()}});
            }
        }
    } catch (const Problem &p) {
        answer({{u"error"_s, p.message()}});
        return 1;
    }
    return 0;
}

// Also for the dialogs, which are drawn by Qt where the system has none.
static QPalette darkPalette()
{
    QPalette p(theme::panel, theme::background);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::BrightText, QPalette::ToolTipText})
        p.setColor(role, theme::text);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, theme::quiet.darker(150));
    p.setColor(QPalette::PlaceholderText, theme::quiet);
    p.setColor(QPalette::Base, theme::background);
    p.setColor(QPalette::AlternateBase, theme::panel);
    p.setColor(QPalette::ToolTipBase, theme::panel);
    p.setColor(QPalette::Highlight, theme::blue);
    p.setColor(QPalette::HighlightedText, theme::onBlue);
    p.setColor(QPalette::Link, theme::blue);
    return p;
}

// On Linux, the file chooser of the desktop (GNOME, KDE...) has to be asked for through its portal.
// Without one, Qt shows its own.
static void useSystemDialogs()
{
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsSet("QT_QPA_PLATFORMTHEME"))
        return;
    auto ask = QDBusMessage::createMethodCall(u"org.freedesktop.portal.Desktop"_s, u"/org/freedesktop/portal/desktop"_s, u"org.freedesktop.DBus.Properties"_s, u"Get"_s);
    ask << u"org.freedesktop.portal.FileChooser"_s << u"version"_s;
    if (QDBusConnection::sessionBus().call(ask, QDBus::Block, 3000).type() == QDBusMessage::ReplyMessage)
        qputenv("QT_QPA_PLATFORMTHEME", "xdgdesktopportal");
#endif
}

int main(int argc, char *argv[])
{
    if (argc == 3 && std::string_view(argv[1]) == "--script") {
        QCoreApplication app(argc, argv);
        return runScript(app.arguments().at(2));
    }
    useSystemDialogs();
    QApplication app(argc, argv);
    // libmpv refuses to work with decimal commas.
    std::setlocale(LC_NUMERIC, "C");
    app.setApplicationName(u"Easy Cut"_s);
    app.setDesktopFileName(u"easycut"_s);
    app.setWindowIcon(QIcon(u":/icon.svg"_s));
    app.setStyle(u"Fusion"_s);
    app.setPalette(darkPalette());
    QFile style(u":/style.qss"_s);
    if (style.open(QIODevice::ReadOnly))
        app.setStyleSheet(QString::fromUtf8(style.readAll()));

    Window window;
    window.show();
    if (app.arguments().size() > 1)
        window.open(app.arguments().at(1));
    return app.exec();
}
