#include "project.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <atomic>
#include <filesystem>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#include <signal.h>
#endif

using namespace Qt::StringLiterals;

namespace {

bool isRunning(qint64 pid)
{
#ifdef Q_OS_WIN
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    return kill(pid_t(pid), 0) == 0 || errno != ESRCH;
#endif
}

// Deletes hidden files of earlier runs that ended without cleaning up, such as in a power cut.
void cleanLeftovers(const QDir &folder)
{
    for (const QString &name : folder.entryList({u".easycut-*"_s}, QDir::Files | QDir::Hidden)) {
        bool ok = false;
        const qint64 pid = name.section(u'-', 1, 1).toLongLong(&ok);
        if (ok && !isRunning(pid))
            QFile::remove(folder.filePath(name));
    }
}

QString checked(const QString &path)
{
    const QFileInfo file(path);
    if (!file.isFile())
        throw Problem(u"File not found: %1"_s.arg(path));
    if (!QStringList{u"mp4"_s, u"mov"_s, u"m4v"_s, u"mkv"_s, u"webm"_s}.contains(file.suffix().toLower()))
        throw Problem(u"Only MP4, MOV, M4V, MKV and WebM videos can be opened."_s);
    cleanLeftovers(file.absoluteDir());
    return file.absoluteFilePath();
}

} // namespace

Project::Project(const QString &path)
    : source(openSource(checked(path)))
    , m_playerStart(source.playerStart)
{
}

Project::~Project()
{
    if (!m_saved && !m_result.isEmpty())
        m_old << m_result;
    forgetOld();
}

void Project::build(const Pieces &pieces)
{
    // The same disk as the source, so that saving is a rename and never a slow copy.
    static std::atomic<int> files = 0;
    const QFileInfo file(source.path);
    const QString out = file.dir().filePath(u".easycut-%1-%2.%3"_s.arg(QCoreApplication::applicationPid()).arg(++files).arg(file.suffix()));
    try {
        m_playerStart = writeResult(source, pieces, out);
    } catch (...) {
        QFile::remove(out);
        throw;
    }
    if (!m_saved && !m_result.isEmpty())
        m_old << m_result;
    m_result = out;
    m_saved = false;
}

void Project::forgetOld()
{
    // Windows doesn't delete a file that is still being played. Those wait for the next time.
    m_old.removeIf([](const QString &path) { return QFile::remove(path) || !QFile::exists(path); });
}

QString Project::save()
{
    if (m_result.isEmpty())
        throw Problem(u"You have not changed anything yet."_s);
    if (m_saved)
        return m_result;
    const QFileInfo file(source.path);
    const auto named = [&](const QString &note) { return file.dir().filePath(u"%1 (%2).%3"_s.arg(file.completeBaseName(), note, file.suffix())); };
    QString out = named(u"cut"_s);
    for (int n = 2; QFileInfo::exists(out); ++n)
        out = named(u"cut %1"_s.arg(n));
    // Not QFile::rename, which copies the whole file when it can't rename it.
    std::error_code error;
    std::filesystem::rename(QFileInfo(m_result).filesystemFilePath(), QFileInfo(out).filesystemFilePath(), error);
    if (error)
        throw Problem(u"Could not save in the folder of the video: %1"_s.arg(QString::fromLocal8Bit(error.message())));
    m_result = out;
    m_saved = true;
    return out;
}
