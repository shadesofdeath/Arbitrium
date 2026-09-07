#include "cleaner.h"
#include "console.h"
#include "scratch.h"
#include "winpaths.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

#include <algorithm>

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace Cleaner {

// ------------------------------------------------------------------------------ targets

const QVector<Target> &targets()
{
    static const QVector<Target> list = [] {
        QVector<Target> t;
        auto add = [&t](const char *id, Kind kind, Group group, QStringList patterns,
                        int keepDays, bool on, const char *noteKey = nullptr,
                        bool takeOwnership = false) {
            Target target;
            target.id = QString::fromLatin1(id);
            target.kind = kind;
            target.group = group;
            target.patterns = std::move(patterns);
            target.keepDays = keepDays;
            target.defaultOn = on;
            if (noteKey)
                target.noteKey = QString::fromLatin1(noteKey);
            target.takeOwnership = takeOwnership;
            t.append(target);
        };
        using S = QString;

        // --- Windows --------------------------------------------------------------
        add("windows-temp", Kind::Files, Group::System,
            {S("%SystemRoot%\\Temp\\*")}, 1, true, "cleaner.note.keepDay");
        add("update-cache", Kind::Files, Group::System,
            {S("%SystemRoot%\\SoftwareDistribution\\Download\\*")}, 0, true,
            "cleaner.note.updateCache");
        add("delivery-optimization", Kind::DeliveryOptimization, Group::System,
            {S("%SystemRoot%\\ServiceProfiles\\NetworkService\\AppData\\Local\\Microsoft"
               "\\Windows\\DeliveryOptimization\\Cache\\*")}, 0, true);
        add("windows-logs", Kind::Files, Group::System,
            {S("%SystemRoot%\\Logs\\CBS\\*"), S("%SystemRoot%\\Logs\\DISM\\*"),
             S("%SystemRoot%\\Logs\\MoSetup\\*"), S("%SystemRoot%\\Logs\\WindowsUpdate\\*")},
            0, true);
        add("crash-dumps", Kind::Files, Group::System,
            {S("%SystemRoot%\\Minidump\\*"), S("%SystemRoot%\\MEMORY.DMP"),
             S("%SystemRoot%\\LiveKernelReports\\*"), S("%LocalAppData%\\CrashDumps\\*")},
            0, true, "cleaner.note.dumps");
        add("error-reports", Kind::Files, Group::System,
            {S("%ProgramData%\\Microsoft\\Windows\\WER\\ReportQueue\\*"),
             S("%ProgramData%\\Microsoft\\Windows\\WER\\ReportArchive\\*"),
             S("%ProgramData%\\Microsoft\\Windows\\WER\\Temp\\*"),
             S("%LocalAppData%\\Microsoft\\Windows\\WER\\ReportQueue\\*"),
             S("%LocalAppData%\\Microsoft\\Windows\\WER\\ReportArchive\\*")},
            0, true);

        // --- this user ------------------------------------------------------------
        add("user-temp", Kind::Files, Group::User,
            {S("%TEMP%\\*")}, 1, true, "cleaner.note.keepDay");
        add("inet-cache", Kind::Files, Group::User,
            {S("%LocalAppData%\\Microsoft\\Windows\\INetCache\\*")}, 0, true);
        add("recycle-bin", Kind::RecycleBin, Group::User, {}, 0, false,
            "cleaner.note.recycleBin");

        // --- programs -------------------------------------------------------------
        add("browser-cache", Kind::Files, Group::Apps,
            {S("%LocalAppData%\\Microsoft\\Edge\\User Data\\*\\Cache\\*"),
             S("%LocalAppData%\\Microsoft\\Edge\\User Data\\*\\Code Cache\\*"),
             S("%LocalAppData%\\Microsoft\\Edge\\User Data\\*\\GPUCache\\*"),
             S("%LocalAppData%\\Google\\Chrome\\User Data\\*\\Cache\\*"),
             S("%LocalAppData%\\Google\\Chrome\\User Data\\*\\Code Cache\\*"),
             S("%LocalAppData%\\Google\\Chrome\\User Data\\*\\GPUCache\\*"),
             S("%LocalAppData%\\BraveSoftware\\Brave-Browser\\User Data\\*\\Cache\\*"),
             S("%LocalAppData%\\BraveSoftware\\Brave-Browser\\User Data\\*\\Code Cache\\*"),
             S("%LocalAppData%\\Vivaldi\\User Data\\*\\Cache\\*"),
             S("%LocalAppData%\\Opera Software\\Opera Stable\\Cache\\*"),
             S("%LocalAppData%\\Mozilla\\Firefox\\Profiles\\*\\cache2\\*")},
            0, true, "cleaner.note.browser");
        add("shader-cache", Kind::Files, Group::Apps,
            {S("%LocalAppData%\\NVIDIA\\DXCache\\*"), S("%LocalAppData%\\NVIDIA\\GLCache\\*"),
             S("%LocalAppData%\\AMD\\DxCache\\*"), S("%LocalAppData%\\AMD\\GLCache\\*"),
             S("%LocalAppData%\\D3DSCache\\*"), S("%LocalAppData%\\Intel\\ShaderCache\\*")},
            0, true, "cleaner.note.shader");
        add("app-caches", Kind::Files, Group::Apps,
            {S("%AppData%\\discord\\Cache\\*"), S("%AppData%\\discord\\Code Cache\\*"),
             S("%AppData%\\discord\\GPUCache\\*"),
             S("%AppData%\\Microsoft\\Teams\\Cache\\*"),
             S("%AppData%\\Microsoft\\Teams\\Code Cache\\*"),
             S("%LocalAppData%\\Steam\\htmlcache\\*"),
             S("%AppData%\\Spotify\\Storage\\*"),
             S("%LocalAppData%\\Packages\\Microsoft.WindowsStore_8wekyb3d8bbwe\\LocalCache\\*")},
            0, true, "cleaner.note.browser");

        // --- with a cost ----------------------------------------------------------
        add("prefetch", Kind::Files, Group::Advanced,
            {S("%SystemRoot%\\Prefetch\\*")}, 0, false, "cleaner.note.prefetch");
        add("upgrade-leftovers", Kind::Files, Group::Advanced,
            {S("%SystemDrive%\\Windows.old"), S("%SystemDrive%\\$Windows.~BT"),
             S("%SystemDrive%\\$Windows.~WS"), S("%SystemDrive%\\$GetCurrent"),
             S("%SystemDrive%\\$SysReset")},
            0, false, "cleaner.note.windowsOld", true);
        add("shadow-copies", Kind::ShadowCopies, Group::Advanced, {}, 0, false,
            "cleaner.note.shadow");
        add("component-store", Kind::ComponentStore, Group::Advanced, {}, 0, false,
            "cleaner.note.componentStore");
        return t;
    }();
    return list;
}

const Target *target(const QString &id)
{
    for (const Target &t : targets())
        if (t.id == id)
            return &t;
    return nullptr;
}

QString groupKey(Group group)
{
    switch (group) {
    case Group::System:   return QStringLiteral("cleaner.section.system");
    case Group::User:     return QStringLiteral("cleaner.section.user");
    case Group::Apps:     return QStringLiteral("cleaner.section.apps");
    case Group::Advanced: break;
    }
    return QStringLiteral("cleaner.section.advanced");
}

// ------------------------------------------------------------------------------ helpers

namespace {

/// The worker's own stop flag, reachable from the free functions below without threading
/// it through every signature. Set by Worker::scan()/clean() on entry; only ever read on
/// the worker thread, which is the one thread that runs any of this.
thread_local const std::atomic<bool> *t_stop = nullptr;

bool interrupted()
{
    if (t_stop && t_stop->load(std::memory_order_relaxed))
        return true;
    return QThread::currentThread()->isInterruptionRequested();
}

/// Whether the directory an environment variable names is one this cleaner is prepared
/// to work under. TEMP, LocalAppData and AppData are what the user targets hang off, and
/// each is a variable any process in the session can set to anything: a TEMP of "C:\" or
/// of the profile folder is not rubbish, whatever the variable says. Refused outright:
/// a drive root, the profile folder, the Windows folder, and anything those two sit
/// under (C:\Users). A pattern under a refused root is skipped, with the reason in the
/// log — once per variable, because every pattern in the list would otherwise repeat it.
bool acceptableRoot(const QString &variable, const QString &value)
{
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(value));
    const QStringList segments = clean.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    // Equal to, or an ancestor of: a TEMP that points at C:\Users is as bad as one that
    // points at the profile itself, since the walk goes down from wherever it starts.
    // A plain C:\Temp, which people do set, is two segments and perfectly fine — the
    // danger is never depth by itself, it is what sits underneath.
    const auto covers = [&clean](const QString &other) {
        if (other.isEmpty())
            return false;
        const QString target = QDir::cleanPath(QDir::fromNativeSeparators(other));
        return target.compare(clean, Qt::CaseInsensitive) == 0
               || target.startsWith(clean + QLatin1Char('/'), Qt::CaseInsensitive);
    };

    const char *reason = nullptr;
    if (segments.size() <= 1)
        reason = "a drive root";
    else if (covers(qEnvironmentVariable("USERPROFILE")))
        reason = "the profile folder or one above it";
    else if (covers(WinPaths::windows()))
        reason = "the Windows folder or one above it";
    if (!reason)
        return true;

    // Worker thread only, like everything in this namespace.
    static QSet<QString> reported;
    if (!reported.contains(variable.toUpper())) {
        reported.insert(variable.toUpper());
        qWarning("cleaner: %%%s%% is %s (%s); the patterns under it are skipped",
                 qUtf8Printable(variable), reason, qUtf8Printable(value));
    }
    return false;
}

/// %VAR% references resolved. SystemRoot and SystemDrive come from the API, like every
/// other Windows directory in this application; the per-user ones can only come from the
/// environment, which is this user's own — the elevated token does not change who that is.
/// An empty string means a variable the machine does not define, or one that names a
/// place acceptableRoot() refuses, and the pattern is skipped rather than turned into a
/// relative path somewhere unexpected.
QString expandVars(const QString &pattern)
{
    QString s = pattern;
    s.replace(QLatin1String("%SystemRoot%"), WinPaths::windows(), Qt::CaseInsensitive);
    s.replace(QLatin1String("%SystemDrive%"), WinPaths::windows().left(2), Qt::CaseInsensitive);

    static const QRegularExpression var(QStringLiteral("%([A-Za-z0-9_()]+)%"));
    QRegularExpressionMatch m;
    while ((m = var.match(s)).hasMatch()) {
        const QString name = m.captured(1);
        const QString value = qEnvironmentVariable(name.toLatin1().constData());
        if (value.isEmpty() || !acceptableRoot(name, value))
            return QString();
        s.replace(m.capturedStart(0), m.capturedLength(0), value);
    }
    return QDir::fromNativeSeparators(s);
}

bool hasWildcard(const QString &segment)
{
    return segment.contains(QLatin1Char('*')) || segment.contains(QLatin1Char('?'));
}

/// What an entry is, asked of the filesystem once. A junction or a symbolic link answers
/// as a link whatever it points at: in Qt 6 a junction is *not* a symlink —
/// QFileInfo::isSymLink() is false for it and QDirIterator walks straight through — so
/// the question is put to the attributes directly, where a junction, a symlink and a
/// mount point all carry FILE_ATTRIBUTE_REPARSE_POINT. A file with the attribute (an
/// app-execution alias, a cloud placeholder, a WOF-compressed file) is still a file to
/// delete; a directory with it is a door into somewhere else, and is never opened.
enum class EntryKind { Missing, File, FileLink, Directory, DirectoryLink };

#ifdef Q_OS_WIN
/// The native spelling with the long-path prefix, so a temp tree deeper than MAX_PATH
/// answers like any other rather than "not found". Everything here is absolute and
/// already clean, which is what the prefix requires.
QString longNative(const QString &path)
{
    QString native = QDir::toNativeSeparators(path);
    if (!native.startsWith(QLatin1String("\\\\")))
        native.prepend(QLatin1String("\\\\?\\"));
    return native;
}

const wchar_t *wide(const QString &s)
{
    return reinterpret_cast<const wchar_t *>(s.utf16());
}
#endif

EntryKind kindOf(const QString &path)
{
#ifdef Q_OS_WIN
    const QString native = longNative(path);
    const DWORD attrs = GetFileAttributesW(wide(native));
    if (attrs == INVALID_FILE_ATTRIBUTES)
        return EntryKind::Missing;
    const bool dir = attrs & FILE_ATTRIBUTE_DIRECTORY;
    if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
        return dir ? EntryKind::DirectoryLink : EntryKind::FileLink;
    return dir ? EntryKind::Directory : EntryKind::File;
#else
    const QFileInfo info(path);
    if (info.isSymLink())
        return info.isDir() ? EntryKind::DirectoryLink : EntryKind::FileLink;
    if (info.isDir())
        return EntryKind::Directory;
    return info.isFile() ? EntryKind::File : EntryKind::Missing;
#endif
}

/// Removes a directory link — a junction, a directory symlink — and never what it points
/// at. RemoveDirectoryW deletes a reparse point as the single entry it is, and refuses a
/// real folder that still holds anything, so even a misjudged entry cannot cost a tree.
void unlinkDirectory(const QString &path)
{
#ifdef Q_OS_WIN
    const QString native = longNative(path);
    const DWORD attrs = GetFileAttributesW(wide(native));
    if (attrs == INVALID_FILE_ATTRIBUTES)
        return;
    if (attrs & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(wide(native), attrs & ~DWORD(FILE_ATTRIBUTE_READONLY));
    RemoveDirectoryW(wide(native));
#else
    if (!QFile::remove(path))
        QDir().rmdir(path);
#endif
}

/// A directory's immediate children, hidden and system ones included. Nothing here
/// recurses on Qt's behalf: the walkers below go down themselves, one directory at a
/// time, so that a link is seen before it is entered.
QFileInfoList children(const QString &dir)
{
    return QDir(dir).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System
                                   | QDir::NoDotAndDotDot);
}

/// The existing paths a pattern names. Segments with wildcards are matched against the
/// directory they sit in; a final `*` lists the folder's contents, which is what "the
/// contents go, the folder stays" means downstream. A wildcard segment in the middle of
/// a pattern ("User Data\*\Cache") does not match a junction: a profile folder that is
/// really a door elsewhere is not walked through. A junction that the final `*` lists is
/// returned as itself, and the delete pass unlinks it without looking inside.
QStringList expand(const QString &pattern)
{
    const QString expanded = expandVars(pattern);
    if (expanded.isEmpty())
        return {};

    QStringList parts = expanded.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return {};

    QStringList current{parts.takeFirst() + QLatin1Char('/')};   // "C:/"
    for (int i = 0; i < parts.size() && !current.isEmpty(); ++i) {
        const QString &segment = parts.at(i);
        const bool last = i == parts.size() - 1;
        QStringList next;
        for (const QString &base : std::as_const(current)) {
            if (hasWildcard(segment)) {
                QDir dir(base);
                const QDir::Filters filters = (last ? QDir::Files | QDir::Dirs : QDir::Dirs)
                                              | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
                const QStringList entries = dir.entryList({segment}, filters);
                for (const QString &entry : entries) {
                    const QString candidate = dir.filePath(entry);
                    if (!last && kindOf(candidate) == EntryKind::DirectoryLink)
                        continue;
                    next << candidate;
                }
            } else {
                const QString candidate = QDir(base).filePath(segment);
                if (QFileInfo::exists(candidate))
                    next << candidate;
            }
        }
        current = next;
    }
    return current;
}

struct Tally
{
    qint64 bytes = 0;
    qint64 files = 0;
    qint64 skipped = 0;
};

/// The newest of the three timestamps a file carries. Modification alone is not enough:
/// a file copied into a temp folder yesterday keeps the modification time it had at its
/// source, which may be years old, and an archive that was just unpacked is the same.
/// Creation says when it arrived here; the metadata change covers a rename or an
/// attribute set on something older. An unknown time is ignored rather than treated as
/// the epoch.
QDateTime newestTime(const QFileInfo &info)
{
    QDateTime newest;
    for (const QFile::FileTime which : {QFile::FileModificationTime, QFile::FileBirthTime,
                                        QFile::FileMetadataChangeTime}) {
        const QDateTime t = info.fileTime(which);
        if (t.isValid() && (!newest.isValid() || t > newest))
            newest = t;
    }
    return newest;
}

bool oldEnough(const QFileInfo &info, int keepDays)
{
    if (keepDays <= 0)
        return true;
    const QDateTime newest = newestTime(info);
    // A file with no readable time at all is left where it is: "old enough" is a claim,
    // and there is nothing to base it on.
    return newest.isValid() && newest < QDateTime::currentDateTime().addDays(-keepDays);
}

/// Sizes everything under \a info that a clean would remove. A directory link is counted
/// as nothing and never entered: a junction out of a temp folder into a real one is
/// exactly the shape a size walk must not go down. Manual recursion, not QDirIterator,
/// for the reason kindOf() gives.
void measureEntry(const QFileInfo &info, int keepDays, Tally *tally)
{
    if (interrupted())
        return;
    switch (kindOf(info.filePath())) {
    case EntryKind::Missing:
    case EntryKind::DirectoryLink:
        return;
    case EntryKind::File:
    case EntryKind::FileLink:
        if (oldEnough(info, keepDays)) {
            tally->bytes += info.size();
            ++tally->files;
        }
        return;
    case EntryKind::Directory:
        break;
    }
    const QFileInfoList entries = children(info.filePath());
    for (const QFileInfo &child : entries) {
        if (interrupted())
            return;
        measureEntry(child, keepDays, tally);
    }
}

void measurePath(const QString &path, int keepDays, Tally *tally)
{
    measureEntry(QFileInfo(path), keepDays, tally);
}

void removeFile(const QFileInfo &info, Tally *tally)
{
    const qint64 size = info.size();
    QFile file(info.filePath());
    if (file.remove()) {
        tally->bytes += size;
        ++tally->files;
        return;
    }
    // Read-only is not "in use". Clear it and try once more; anything that still
    // refuses is open somewhere, and is counted rather than fought over.
    file.setPermissions(file.permissions() | QFile::WriteOwner | QFile::WriteUser);
    if (file.remove()) {
        tally->bytes += size;
        ++tally->files;
        return;
    }
    ++tally->skipped;
}

/// Removes what measureEntry() counted, then the folders that emptied out, bottom-up —
/// the recursion is the ordering. \a self says whether \a info itself goes when it is
/// empty, or when it is a link.
///
/// A directory link anywhere in the tree is unlinked and never entered. Windows.old keeps
/// a Users\<name> tree whose AppData junctions point at the *live* profile, and a temp
/// folder can hold a junction into a project; walking either would empty the target and
/// then remove the link, which is the data loss this walker exists to rule out.
void removeEntry(const QFileInfo &info, int keepDays, bool self, Tally *tally)
{
    if (interrupted())
        return;
    const QString path = info.filePath();
    switch (kindOf(path)) {
    case EntryKind::Missing:
        return;
    case EntryKind::DirectoryLink:
        if (self)
            unlinkDirectory(path);
        return;
    case EntryKind::File:
    case EntryKind::FileLink:
        if (oldEnough(info, keepDays))
            removeFile(info, tally);
        return;
    case EntryKind::Directory:
        break;
    }

    const QFileInfoList entries = children(path);
    for (const QFileInfo &child : entries) {
        if (interrupted())
            return;
        removeEntry(child, keepDays, true, tally);
    }
    // rmdir refuses a folder that still holds anything, which is what keeps a folder
    // that lost only some of its files — or none, because they were too young.
    if (self)
        QDir().rmdir(path);
}

void removePath(const QString &path, int keepDays, bool self, Tally *tally)
{
    removeEntry(QFileInfo(path), keepDays, self, tally);
}

/// The full path of one of the Windows console tools, from System32 and nowhere else.
QString tool(const char *name)
{
    return WinPaths::system32() + QLatin1Char('\\') + QString::fromLatin1(name);
}

/// Runs a program to completion in this (worker) thread and returns its exit code, -1 when
/// it could not be started, was killed by a cancel, or ran past \a timeoutMs. Output is
/// collected for the caller that wants it.
///
/// The wait is sliced so a cancel — the window closing, mostly — lands within a quarter
/// second: the child is killed here, on the thread that owns the QProcess, and the
/// worker unwinds to its loop, which reads the same flag and stops. DISM is killed like
/// anything else; component-store servicing is transactional and picks itself up at the
/// next servicing pass, which beats holding the exit for as long as it takes.
int run(const QString &program, const QStringList &arguments, QString *output = nullptr,
        int timeoutMs = 30 * 60 * 1000)
{
    if (program.isEmpty() || !QFileInfo::exists(program) || interrupted())
        return -1;
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    process.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
#endif
    process.start();
    if (!process.waitForStarted(10000))
        return -1;

    QElapsedTimer clock;
    clock.start();
    while (!process.waitForFinished(250)) {
        if (process.state() == QProcess::NotRunning)
            break;
        if (interrupted() || clock.elapsed() > timeoutMs) {
            process.kill();
            process.waitForFinished(5000);
            return -1;
        }
    }
    if (output)
        *output = Console::decode(process.readAll()).trimmed();
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

/// Runs a PowerShell script through a file, the way ActionEngine does — a -Command line
/// would have to survive two rounds of quoting — and returns what it printed. The file
/// goes through Scratch, which puts it where only an administrator can write: this
/// process is elevated, and a script it is about to run must not sit in a folder every
/// process of the same user can swap a file into.
int runPowerShell(const QString &script, QString *output)
{
    const QString powershell = WinPaths::powershell();
    if (powershell.isEmpty())
        return -1;
    QString error;
    const QString path = Scratch::writeScript(
        QStringLiteral("cleaner"), QStringLiteral("$ErrorActionPreference = 'Stop'\n") + script,
        &error);
    if (path.isEmpty()) {
        qWarning("cleaner: %s", qUtf8Printable(error));
        return -1;
    }
    const int code = run(powershell,
                         {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                          QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                          QStringLiteral("-File"), QDir::toNativeSeparators(path)},
                         output);
    Scratch::discard(path);
    return code;
}

/// "bytes|copies|volumes" for the shadow copies on the machine. A clean keeps the newest
/// copy on each volume, so the number of volumes is what the removable count is short by.
bool measureShadows(qint64 *bytes, qint64 *count, qint64 *volumes)
{
    QString out;
    const int code = runPowerShell(QStringLiteral(
        "$used = (Get-CimInstance Win32_ShadowStorage -ErrorAction SilentlyContinue | "
        "Measure-Object -Property UsedSpace -Sum).Sum\n"
        "$copies = @(Get-CimInstance Win32_ShadowCopy -ErrorAction SilentlyContinue)\n"
        "$volumes = @($copies | Select-Object -ExpandProperty VolumeName -Unique).Count\n"
        "Write-Output ('{0}|{1}|{2}' -f [int64]$used, [int64]$copies.Count, [int64]$volumes)"),
        &out);
    if (code != 0)
        return false;
    const QStringList parts = out.section(QLatin1Char('\n'), -1).split(QLatin1Char('|'));
    if (parts.size() != 3)
        return false;
    *bytes = parts.at(0).trimmed().toLongLong();
    *count = parts.at(1).trimmed().toLongLong();
    *volumes = parts.at(2).trimmed().toLongLong();
    return true;
}

Tally measureFiles(const Target &t)
{
    Tally tally;
    for (const QString &pattern : t.patterns) {
        const QStringList paths = expand(pattern);
        for (const QString &path : paths) {
            if (interrupted())
                return tally;
            measurePath(path, t.keepDays, &tally);
        }
    }
    return tally;
}

#ifdef Q_OS_WIN
bool measureRecycleBin(qint64 *bytes, qint64 *items)
{
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info)))
        return false;
    *bytes = qint64(info.i64Size);
    *items = qint64(info.i64NumItems);
    return true;
}
#endif

} // namespace

// ------------------------------------------------------------------------------- worker

void Worker::scan()
{
    t_stop = &m_stop;
    for (const Target &t : targets()) {
        if (interrupted())
            break;
        switch (t.kind) {
        case Kind::Files:
        case Kind::DeliveryOptimization: {
            const Tally tally = measureFiles(t);
            Q_EMIT measured(t.id, tally.bytes, tally.files);
            break;
        }
        case Kind::RecycleBin: {
            qint64 bytes = 0;
            qint64 items = 0;
#ifdef Q_OS_WIN
            if (measureRecycleBin(&bytes, &items))
                Q_EMIT measured(t.id, bytes, items);
            else
#endif
                Q_EMIT measured(t.id, -1, 0);
            break;
        }
        case Kind::ShadowCopies: {
            qint64 bytes = 0;
            qint64 count = 0;
            qint64 volumes = 0;
            if (measureShadows(&bytes, &count, &volumes)) {
                // What a clean frees is every copy but the newest on each volume; the
                // storage figure is for all of them, and CIM does not split it, so the
                // count is the honest number and the size an upper bound.
                const qint64 removable = qMax<qint64>(0, count - volumes);
                Q_EMIT measured(t.id, removable > 0 ? bytes : 0, removable);
            } else {
                Q_EMIT measured(t.id, -1, 0);
            }
            break;
        }
        case Kind::ComponentStore:
            // DISM's AnalyzeComponentStore takes a minute and answers in the display
            // language; the row says "cannot be measured" rather than guessing.
            Q_EMIT measured(t.id, -1, 0);
            break;
        }
    }
    Q_EMIT scanFinished();
}

void Worker::clean(const QStringList &ids)
{
    t_stop = &m_stop;
    qint64 total = 0;
    for (const Target &t : targets()) {
        if (!ids.contains(t.id))
            continue;
        if (interrupted())
            break;

        Tally tally;
        QString error;
        switch (t.kind) {
        case Kind::Files: {
            for (const QString &pattern : t.patterns) {
                const bool contents = pattern.endsWith(QLatin1String("\\*"));
                const QStringList paths = expand(pattern);
                for (const QString &path : paths) {
                    if (interrupted())
                        break;
                    if (t.takeOwnership) {
                        // Windows.old and the upgrade folders belong to TrustedInstaller
                        // and SYSTEM, with an ACL that turns an administrator away; the
                        // same two tools the take-ownership verb uses, from System32.
                        // icacls gets /L so it rewrites the ACL of a junction or symlink
                        // rather than of what it points at, as ownership.cpp does.
                        // takeown has no such switch and does follow links; that is
                        // tolerable only because the delete pass below never enters a
                        // directory link, so an ACL takeown widened through one is not
                        // followed by a removal through it.
                        const QString native = QDir::toNativeSeparators(path);
                        run(tool("takeown.exe"), {QStringLiteral("/F"), native, QStringLiteral("/R"),
                                                  QStringLiteral("/D"), QStringLiteral("Y")});
                        run(tool("icacls.exe"), {native, QStringLiteral("/grant:r"),
                                                 QStringLiteral("*S-1-5-32-544:F"), QStringLiteral("/T"),
                                                 QStringLiteral("/C"), QStringLiteral("/L"),
                                                 QStringLiteral("/Q")});
                    }
                    // A pattern that named the folder outright takes the folder with it;
                    // a `\*` pattern already expanded to the children, each of which goes
                    // whole, so `self` is true for both — the folder the `*` stood in
                    // was never in the list.
                    Q_UNUSED(contents);
                    removePath(path, t.keepDays, true, &tally);
                }
            }
            break;
        }
        case Kind::RecycleBin: {
#ifdef Q_OS_WIN
            qint64 bytes = 0;
            qint64 items = 0;
            measureRecycleBin(&bytes, &items);
            const HRESULT hr = SHEmptyRecycleBinW(nullptr, nullptr,
                                                  SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
            // S_OK, or the "already empty" answer some builds give as an error code.
            if (SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || items == 0) {
                tally.bytes = bytes;
                tally.files = items;
            } else {
                error = QStringLiteral("SHEmptyRecycleBin 0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0'));
            }
#endif
            break;
        }
        case Kind::DeliveryOptimization: {
            const Tally before = measureFiles(t);
            QString out;
            const int code = runPowerShell(
                QStringLiteral("Delete-DeliveryOptimizationCache -Force | Out-Null"), &out);
            if (code != 0) {
                // The cmdlet is 1709+; on anything older, or if it refuses, the cache
                // folder itself is still just files.
                for (const QString &pattern : t.patterns)
                    for (const QString &path : expand(pattern))
                        removePath(path, 0, true, &tally);
            }
            const Tally after = measureFiles(t);
            tally.bytes = qMax<qint64>(0, before.bytes - after.bytes);
            tally.files = qMax<qint64>(0, before.files - after.files);
            tally.skipped = after.files;
            break;
        }
        case Kind::ShadowCopies: {
            qint64 before = 0;
            qint64 count = 0;
            qint64 volumes = 0;
            measureShadows(&before, &count, &volumes);
            QString out;
            // Per volume, not globally: sorted as one list, the newest copy of a second
            // volume is older than the newest of the first and would go with the rest,
            // leaving that volume with no restore point at all.
            const int code = runPowerShell(QStringLiteral(
                "Get-CimInstance Win32_ShadowCopy | Group-Object -Property VolumeName | "
                "ForEach-Object { $_.Group | Sort-Object InstallDate | Select-Object -SkipLast 1 } | "
                "Remove-CimInstance"), &out);
            if (code != 0) {
                error = out.section(QLatin1Char('\n'), 0, 0);
            } else {
                qint64 after = 0;
                qint64 left = 0;
                qint64 volumesLeft = 0;
                measureShadows(&after, &left, &volumesLeft);
                tally.bytes = qMax<qint64>(0, before - after);
                tally.files = qMax<qint64>(0, count - left);
            }
            break;
        }
        case Kind::ComponentStore: {
            QString out;
            const int code = run(tool("Dism.exe"),
                                 {QStringLiteral("/Online"), QStringLiteral("/Cleanup-Image"),
                                  QStringLiteral("/StartComponentCleanup")},
                                 &out);
            // 3010 is "done, restart to finish", which is success for this purpose.
            if (code != 0 && code != 3010)
                error = QStringLiteral("DISM %1").arg(code);
            break;
        }
        }

        total += tally.bytes;
        Q_EMIT cleaned(t.id, tally.bytes, tally.skipped, error);
    }
    Q_EMIT cleanFinished(total);
}

// ------------------------------------------------------------------------------- engine

Engine::Engine(QObject *parent)
    : QObject(parent)
    , m_thread(new QThread(this))
    , m_worker(new Worker)
{
    m_thread->setObjectName(QStringLiteral("cleaner"));
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);

    // Cross-thread, so every one of these is queued and lands on the GUI thread.
    connect(m_worker, &Worker::measured, this, &Engine::measured);
    connect(m_worker, &Worker::cleaned, this, &Engine::cleaned);
    connect(m_worker, &Worker::scanFinished, this, [this] {
        m_scanning = false;
        Q_EMIT scanFinished();
    });
    connect(m_worker, &Worker::cleanFinished, this, [this](qint64 freed) {
        m_cleaning = false;
        Q_EMIT cleanFinished(freed);
    });

    m_thread->start();
}

Engine::~Engine()
{
    // Cooperative, and then a real wait: a QThread destroyed while it is still running
    // aborts the process, and terminate() leaves the child and the filesystem wherever
    // they were. The walkers stop between entries and the process wait within a quarter
    // second, so this is short in practice even in the middle of DISM.
    cancel();
    // The QThread flag too, here and not in cancel(): it only clears when the thread is
    // started again, so a cancel() that set it would leave every later job dead on
    // arrival. This thread is not coming back.
    m_thread->requestInterruption();
    m_thread->quit();
    m_thread->wait();
}

void Engine::cancel()
{
    m_worker->requestStop();
}

void Engine::scan()
{
    if (busy())
        return;
    m_scanning = true;
    m_worker->clearStop();
    Worker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker] { worker->scan(); }, Qt::QueuedConnection);
}

void Engine::clean(const QStringList &ids)
{
    if (busy() || ids.isEmpty())
        return;
    m_cleaning = true;
    m_worker->clearStop();
    Worker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker, ids] { worker->clean(ids); }, Qt::QueuedConnection);
}

} // namespace Cleaner
