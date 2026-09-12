#include "trustedinstaller.h"

#include "registry.h"
#include "winpaths.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

#include <vector>

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace TrustedInstaller {
namespace {

#ifdef Q_OS_WIN

/// Windows' own words for an error code, or the hex code when it has none.
QString win32Message(DWORD code)
{
    LPWSTR buffer = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                                       | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    QString message = (n && buffer) ? QString::fromWCharArray(buffer, int(n)).trimmed() : QString();
    if (buffer)
        LocalFree(buffer);
    if (message.isEmpty())
        message = QStringLiteral("0x%1").arg(code, 8, 16, QLatin1Char('0'));
    return QStringLiteral("%1 (%2)").arg(message).arg(code);
}

/// Turns on one privilege in this process's own token. SeDebugPrivilege is what lets us
/// open the TrustedInstaller process, which runs as SYSTEM. Best effort — an elevated
/// token holds it, and the call that needs it reports its own failure if it does not.
void enablePrivilege(const wchar_t *name)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return;
    LUID luid{};
    if (LookupPrivilegeValueW(nullptr, name, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    }
    CloseHandle(token);
}

/// Ensures the TrustedInstaller service is running and returns its process id, or 0.
///
/// The service stops itself again after a short idle, so it is started on demand rather
/// than assumed. QueryServiceStatusEx is what hands back the pid — the CIM query the deep
/// probe uses would work too, but this keeps the whole launch on the SCM API. \a error is
/// the Win32 step that failed, when one did; a service that simply never reached RUNNING
/// leaves it empty, and the caller words that case itself.
DWORD startTrustedInstaller(QString *error)
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        *error = win32Message(GetLastError());
        return 0;
    }

    SC_HANDLE service = OpenServiceW(scm, L"TrustedInstaller",
                                     SERVICE_START | SERVICE_QUERY_STATUS);
    if (!service) {
        *error = win32Message(GetLastError());
        CloseServiceHandle(scm);
        return 0;
    }

    DWORD pid = 0;
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;

    // Kick it, ignoring "already running". Then poll up to ~15s: the service can report
    // START_PENDING for a moment, and a pid only exists once it is actually RUNNING. This
    // is the wait that keeps launch() off the GUI thread.
    if (!StartServiceW(service, 0, nullptr)) {
        const DWORD err = GetLastError();
        if (err != ERROR_SERVICE_ALREADY_RUNNING)
            *error = win32Message(err);
    }

    for (int attempt = 0; attempt < 50; ++attempt) {
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                 reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)) {
            if (status.dwCurrentState == SERVICE_RUNNING && status.dwProcessId) {
                pid = status.dwProcessId;
                break;
            }
            // If it fell back to STOPPED between polls, ask again.
            if (status.dwCurrentState == SERVICE_STOPPED)
                StartServiceW(service, 0, nullptr);
        }
        Sleep(300);
    }

    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return pid;
}

/// The command line to hand CreateProcess, and whether it opens a console window.
///
/// An executable is run directly. Anything else — a .bat, a .msi, a .ptx, a plain
/// document — is opened through `cmd /c start`, which resolves the file's association and
/// launches its handler as a child of the TrustedInstaller cmd, i.e. also as
/// TrustedInstaller. That is the one phrasing that covers "a program or a file" without
/// guessing what the file is.
QString buildCommandLine(const QString &program, const QString &arguments, bool *newConsole)
{
    const QString native = QDir::toNativeSeparators(program);
    const QString suffix = QFileInfo(program).suffix().toLower();
    const bool runnable = suffix == QLatin1String("exe") || suffix == QLatin1String("com")
                          || suffix == QLatin1String("scr");

    if (runnable) {
        // A console program gets its own console; a GUI one ignores the flag. Either way
        // the launched thing is what the user sees, so a fresh console is right here.
        *newConsole = true;
        QString cmd = QLatin1Char('"') + native + QLatin1Char('"');
        if (!arguments.isEmpty())
            cmd += QLatin1Char(' ') + arguments;
        return cmd;
    }

    // The wrapper cmd is plumbing, not something to show, so it runs windowless; the app
    // `start` opens appears on its own. The empty "" is start's title argument, which it
    // needs so a quoted path is not mistaken for one. The shell comes from System32, not
    // from ComSpec: this process is elevated and ComSpec is one more variable anyone in
    // the session can set.
    *newConsole = false;
    const QString shell = WinPaths::system32() + QStringLiteral("\\cmd.exe");
    QString cmd = QLatin1Char('"') + QDir::toNativeSeparators(shell)
                  + QStringLiteral("\" /c start \"\" \"") + native + QLatin1Char('"');
    if (!arguments.isEmpty())
        cmd += QLatin1Char(' ') + arguments;
    return cmd;
}

/// Where a bare name is looked for: System32, the Windows folder, then PATH — but only
/// its absolute entries. SearchPathW with a null path searches the current directory and
/// this executable's own folder before anything else, which for an elevated process
/// means a name typed into the field resolves to whatever a program dropped next to it;
/// a relative PATH entry (a "." left by a careless installer) is the same hole spelled
/// differently. An explicit list has none of that, and puts the system's own tools first,
/// the way the SafeProcessSearchMode policy does.
QString safeSearchPath()
{
    QStringList dirs{WinPaths::system32(), WinPaths::windows()};
    const QStringList entries = qEnvironmentVariable("PATH").split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &raw : entries) {
        QString dir = raw.trimmed();
        if (dir.size() >= 2 && dir.startsWith(QLatin1Char('"')) && dir.endsWith(QLatin1Char('"')))
            dir = dir.mid(1, dir.size() - 2).trimmed();
        // Absolute is a drive letter with a separator behind it, or a UNC path; anything
        // else is relative to a directory nobody chose.
        const bool onDrive = dir.size() >= 3 && dir.at(0).isLetter() && dir.at(1) == QLatin1Char(':')
                             && (dir.at(2) == QLatin1Char('\\') || dir.at(2) == QLatin1Char('/'));
        const bool unc = dir.startsWith(QLatin1String("\\\\"));
        if (!onDrive && !unc)
            continue;
        if (!dirs.contains(dir, Qt::CaseInsensitive))
            dirs << dir;
    }
    return dirs.join(QLatin1Char(';'));
}

#endif   // Q_OS_WIN

} // namespace

bool available()
{
#ifdef Q_OS_WIN
    return Registry::isElevated();
#else
    return false;
#endif
}

QString resolve(const QString &program)
{
    const QString name = program.trimmed();
    if (name.isEmpty())
        return QString();
    if (QFileInfo::exists(name))
        return QDir::toNativeSeparators(QFileInfo(name).absoluteFilePath());
#ifdef Q_OS_WIN
    // Only a bare name is searched for; a path that does not exist is simply that.
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('/')))
        return QString();
    const bool hasExtension = !QFileInfo(name).suffix().isEmpty();

    // The system directories and PATH, in the order safeSearchPath() explains.
    std::vector<wchar_t> buffer(32768);
    const std::wstring wname = name.toStdWString();
    const std::wstring wpath = safeSearchPath().toStdWString();
    const DWORD n = SearchPathW(wpath.c_str(), wname.c_str(), hasExtension ? nullptr : L".exe",
                                DWORD(buffer.size()), buffer.data(), nullptr);
    if (n > 0 && n < buffer.size())
        return QString::fromWCharArray(buffer.data(), int(n));

    // Then App Paths, the value being the full path — often quoted, sometimes with
    // environment variables, which RegGetValue expands. The machine-wide hive only: the
    // per-user one is writable without elevation, and a launch from here is not.
    const QString key = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\")
                        + name + (hasExtension ? QString() : QStringLiteral(".exe"));
    const std::wstring wkey = key.toStdWString();
    DWORD size = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, wkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, &size)
            != ERROR_SUCCESS
        || size == 0)
        return QString();
    std::vector<wchar_t> value(size / sizeof(wchar_t) + 1);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, wkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value.data(), &size)
        != ERROR_SUCCESS)
        return QString();
    QString path = QString::fromWCharArray(value.data()).trimmed();
    if (path.size() >= 2 && path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')))
        path = path.mid(1, path.size() - 2);
    if (!path.isEmpty() && QFileInfo::exists(path))
        return QDir::toNativeSeparators(path);
#endif
    return QString();
}

RunResult runFileAndWait(const QString &program, const QString &arguments, int timeoutMs)
{
    RunResult result;

#ifdef Q_OS_WIN
    if (program.trimmed().isEmpty()) {
        result.summaryKey = QStringLiteral("ti.err.noTarget");
        return result;
    }
    if (!Registry::isElevated()) {
        result.summaryKey = QStringLiteral("ti.err.notElevated");
        return result;
    }
    const QString target = resolve(program);
    if (target.isEmpty()) {
        result.summaryKey = QStringLiteral("ti.err.notFound");
        result.detail = QDir::toNativeSeparators(program);
        return result;
    }
    result.program = target;

    enablePrivilege(SE_DEBUG_NAME);

    QString error;
    const DWORD tiPid = startTrustedInstaller(&error);
    if (!tiPid) {
        result.summaryKey = error.isEmpty() ? QStringLiteral("ti.err.notRunning")
                                            : QStringLiteral("ti.err.service");
        result.detail = error;
        return result;
    }

    HANDLE tiProcess = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, tiPid);
    if (!tiProcess) {
        result.summaryKey = QStringLiteral("ti.err.open");
        result.detail = win32Message(GetLastError());
        return result;
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    auto *attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        HeapAlloc(GetProcessHeap(), 0, attrSize));

    const bool initialised = attrList != nullptr
                             && InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize);
    const bool prepared = initialised
                          && UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                                       &tiProcess, sizeof(tiProcess), nullptr, nullptr);
    if (!prepared) {
        result.summaryKey = QStringLiteral("ti.err.prepare");
        result.detail = win32Message(GetLastError());
        if (initialised)
            DeleteProcThreadAttributeList(attrList);
        if (attrList)
            HeapFree(GetProcessHeap(), 0, attrList);
        CloseHandle(tiProcess);
        return result;
    }

    // The program directly, with its arguments — this path is for an executable (powershell)
    // the caller has already resolved, never a document, so there is no cmd wrapper to run.
    QString commandLine = QLatin1Char('"') + QDir::toNativeSeparators(target) + QLatin1Char('"');
    if (!arguments.isEmpty())
        commandLine += QLatin1Char(' ') + arguments;
    std::wstring cmdBuffer = commandLine.toStdWString();
    cmdBuffer.push_back(L'\0');

    const std::wstring dirBuffer = QDir::toNativeSeparators(QFileInfo(target).absolutePath()).toStdWString();

    wchar_t desktop[] = L"WinSta0\\Default";

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.lpDesktop = desktop;
    startup.lpAttributeList = attrList;

    PROCESS_INFORMATION info{};
    const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW;

    const BOOL created = CreateProcessW(
        nullptr, cmdBuffer.data(), nullptr, nullptr, FALSE, flags, nullptr,
        dirBuffer.empty() ? nullptr : dirBuffer.c_str(),
        reinterpret_cast<LPSTARTUPINFOW>(&startup), &info);

    if (created) {
        result.launched = true;
        CloseHandle(info.hThread);
        const DWORD waited = WaitForSingleObject(info.hProcess, timeoutMs < 0 ? INFINITE : DWORD(timeoutMs));
        if (waited == WAIT_OBJECT_0) {
            DWORD code = 0;
            if (GetExitCodeProcess(info.hProcess, &code)) {
                result.finished = true;
                result.exitCode = code;
                result.ok = code == 0;
            } else {
                result.summaryKey = QStringLiteral("ti.err.exit");
                result.detail = win32Message(GetLastError());
            }
        } else {
            // Still running when the wait ran out, or the wait itself failed. The process
            // is left to finish on its own — a half-applied Defender toggle is better than
            // a killed one — and the caller is told it did not complete.
            result.summaryKey = QStringLiteral("ti.err.timeout");
        }
        CloseHandle(info.hProcess);
    } else {
        result.summaryKey = QStringLiteral("ti.err.create");
        result.detail = win32Message(GetLastError());
    }

    DeleteProcThreadAttributeList(attrList);
    HeapFree(GetProcessHeap(), 0, attrList);
    CloseHandle(tiProcess);
#else
    Q_UNUSED(program);
    Q_UNUSED(arguments);
    Q_UNUSED(timeoutMs);
    result.summaryKey = QStringLiteral("ti.err.windowsOnly");
#endif

    return result;
}

Result launch(const QString &program, const QString &arguments, const QString &workingDir)
{
    Result result;

#ifdef Q_OS_WIN
    if (program.trimmed().isEmpty()) {
        result.summaryKey = QStringLiteral("ti.err.noTarget");
        return result;
    }
    if (!Registry::isElevated()) {
        result.summaryKey = QStringLiteral("ti.err.notElevated");
        return result;
    }
    const QString target = resolve(program);
    if (target.isEmpty()) {
        result.summaryKey = QStringLiteral("ti.err.notFound");
        result.detail = QDir::toNativeSeparators(program);
        return result;
    }
    result.program = target;

    enablePrivilege(SE_DEBUG_NAME);

    QString error;
    const DWORD tiPid = startTrustedInstaller(&error);
    if (!tiPid) {
        // A step that failed has its message; a service that simply never came up has
        // nothing to quote, and gets the sentence for that instead.
        result.summaryKey = error.isEmpty() ? QStringLiteral("ti.err.notRunning")
                                            : QStringLiteral("ti.err.service");
        result.detail = error;
        return result;
    }

    // Only the right to be named as a parent; nothing is read out of the process.
    HANDLE tiProcess = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, tiPid);
    if (!tiProcess) {
        result.summaryKey = QStringLiteral("ti.err.open");
        result.detail = win32Message(GetLastError());
        return result;
    }

    // One attribute: the parent process. InitializeProcThreadAttributeList is called once
    // to size the buffer and once to fill it.
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    auto *attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        HeapAlloc(GetProcessHeap(), 0, attrSize));

    // Tracked apart from `prepared`, the way shell.cpp does it: a list that was
    // initialised has to go through DeleteProcThreadAttributeList before its buffer is
    // freed, and one that was not must not — freeing the buffer alone leaks what the
    // list allocated inside it.
    const bool initialised = attrList != nullptr
                             && InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize);
    const bool prepared = initialised
                          && UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                                       &tiProcess, sizeof(tiProcess), nullptr, nullptr);
    if (!prepared) {
        result.summaryKey = QStringLiteral("ti.err.prepare");
        result.detail = win32Message(GetLastError());
        if (initialised)
            DeleteProcThreadAttributeList(attrList);
        if (attrList)
            HeapFree(GetProcessHeap(), 0, attrList);
        CloseHandle(tiProcess);
        return result;
    }

    bool newConsole = true;
    const QString commandLine = buildCommandLine(target, arguments, &newConsole);

    // CreateProcess writes into the command-line buffer, so it cannot be a literal.
    std::wstring cmdBuffer = commandLine.toStdWString();
    cmdBuffer.push_back(L'\0');

    const QString effectiveDir = workingDir.isEmpty()
                                     ? QFileInfo(target).absolutePath()
                                     : workingDir;
    const std::wstring dirBuffer = QDir::toNativeSeparators(effectiveDir).toStdWString();

    // The interactive desktop, named explicitly. TrustedInstaller is a session-0 service,
    // and a child that inherits its token would otherwise land on the invisible session-0
    // desktop — the program would run and never appear. WinSta0\Default is the desk the
    // signed-in user is looking at. A mutable buffer because lpDesktop is not const.
    wchar_t desktop[] = L"WinSta0\\Default";

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.lpDesktop = desktop;
    startup.lpAttributeList = attrList;

    PROCESS_INFORMATION info{};
    const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT
                        | (newConsole ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW);

    const BOOL created = CreateProcessW(
        nullptr, cmdBuffer.data(), nullptr, nullptr, FALSE, flags, nullptr,
        dirBuffer.empty() ? nullptr : dirBuffer.c_str(),
        reinterpret_cast<LPSTARTUPINFOW>(&startup), &info);

    if (created) {
        result.ok = true;
        result.pid = info.dwProcessId;
        result.summaryKey = QStringLiteral("ti.launched");
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    } else {
        result.summaryKey = QStringLiteral("ti.err.create");
        result.detail = win32Message(GetLastError());
    }

    DeleteProcThreadAttributeList(attrList);
    HeapFree(GetProcessHeap(), 0, attrList);
    CloseHandle(tiProcess);
#else
    Q_UNUSED(program);
    Q_UNUSED(arguments);
    Q_UNUSED(workingDir);
    result.summaryKey = QStringLiteral("ti.err.windowsOnly");
#endif

    return result;
}

} // namespace TrustedInstaller
