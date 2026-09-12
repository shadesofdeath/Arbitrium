#include "actionengine.h"
#include "console.h"
#include "scratch.h"
#include "trustedinstaller.h"
#include "winpaths.h"
#include "i18n.h"

#include "action.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QtConcurrent>

ActionEngine::ActionEngine(QObject *parent)
    : QObject(parent)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    m_logPath = dir + QStringLiteral("/actions.log");
}

void ActionEngine::run(const Action &action)
{
    if (running())
        return;

    // The Defender toggles are the only actions that write keys locked to TrustedInstaller,
    // and they carry the flag that routes them there. Everything else runs with this app's
    // own elevated token, which is all it needs.
    if (action.trustedInstaller)
        runAsTrustedInstaller(action);
    else
        runElevated(action);
}

void ActionEngine::runElevated(const Action &action)
{
    // Resolved before the script is written, so a machine that cannot run this fails with
    // one message and no leftover file. A bare name would be resolved by QProcess against
    // PATH, in an elevated process, for a program about to be handed a script — the same
    // hole winpaths.h closes for the two probes. There is deliberately no fallback to the
    // bare name: nothing else should be allowed to answer to "powershell" here.
    const QString powershell = WinPaths::powershell();
    if (powershell.isEmpty()) {
        Q_EMIT finished(action.id, false, Locale::tr(QStringLiteral("err.noPowerShell")));
        return;
    }

    // Through Scratch rather than a fixed action.ps1 in %APPDATA%: that file was
    // writable by any process of the same user, and the elevated PowerShell below runs
    // whatever it holds. Scratch puts a freshly named file in an administrators-only
    // directory, adds the BOM PowerShell 5 needs for the Turkish text, and — unlike the
    // unchecked writes that used to sit here — reports a write that did not complete.
    QString error;
    m_scriptPath = Scratch::writeScript(QStringLiteral("action"), action.script(), &error);
    if (m_scriptPath.isEmpty()) {
        Q_EMIT finished(action.id, false, Locale::tr(QStringLiteral("err.scriptWrite")));
        return;
    }

    m_runningId = action.id;
    m_runningName = action.name;

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    m_process->setProgram(powershell);
    m_process->setArguments({QStringLiteral("-NoProfile"),
                             QStringLiteral("-NonInteractive"),
                             QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                             QStringLiteral("-File"), QDir::toNativeSeparators(m_scriptPath)});

    connect(m_process, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus) { onFinished(exitCode); });

    // Only the two errors that mean the run is over end it here: a process that never
    // started, and one that died, for which finished() may or may not still follow (it
    // does after a crash, and onFinished() ignores the second call). A read error or an
    // "unknown" one arrives while the process is still going, and treating those as the
    // end used to declare an action finished — and re-enable its row — with DISM still
    // running behind it.
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError kind) {
        if (!m_process)
            return;
        if (kind == QProcess::FailedToStart || kind == QProcess::Crashed) {
            onFinished(-1);
            return;
        }
        qWarning("action %s: process error %d while running; waiting for it to finish",
                 qUtf8Printable(m_runningId), int(kind));
    });

    // Announced before the launch, not after it. QProcess::start() reports a failure to
    // launch synchronously — errorOccurred fires from inside the call — so emitting
    // started() afterwards delivered finished() first: the page re-enabled the row, wrote
    // the result, and was then told the action had just begun, leaving it dimmed and
    // reading "çalışıyor" forever. m_process is already set here, so running() is true
    // for anything the signal reaches.
    Q_EMIT started(action.id);
    m_process->start();
}

void ActionEngine::runAsTrustedInstaller(const Action &action)
{
    const QString powershell = WinPaths::powershell();
    if (powershell.isEmpty()) {
        Q_EMIT finished(action.id, false, Locale::tr(QStringLiteral("err.noPowerShell")));
        return;
    }

    QString error;
    m_scriptPath = Scratch::writeScript(QStringLiteral("ti-action"), action.script(), &error);
    if (m_scriptPath.isEmpty()) {
        Q_EMIT finished(action.id, false, Locale::tr(QStringLiteral("err.scriptWrite")));
        return;
    }

    // The TrustedInstaller child comes up with its own token, not this process's, so its
    // output cannot be read back through a pipe the way an elevated QProcess's is. Instead
    // the script drops its one ARB result line into a file under the same
    // administrators-and-SYSTEM directory the script itself lives in — Scratch::directory()
    // — and that is read once the run ends. Cleared first so a stale line from a previous
    // run cannot be mistaken for this one's outcome.
    const QString dir = Scratch::directory();
    m_resultPath = dir.isEmpty() ? QString() : dir + QStringLiteral("/ti-action.result");
    if (!m_resultPath.isEmpty())
        QFile::remove(m_resultPath);

    m_runningId = action.id;
    m_runningName = action.name;

    const QString arguments =
        QStringLiteral("-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"")
        + QDir::toNativeSeparators(m_scriptPath) + QLatin1Char('"');

    // On a worker thread: runFileAndWait() starts the TrustedInstaller service (up to
    // fifteen seconds) and then blocks for the whole script, neither of which belongs on
    // the GUI thread. QtConcurrent + QFutureWatcher is the same shape tilauncherpage uses.
    m_tiWatcher = new QFutureWatcher<TrustedInstaller::RunResult>(this);
    connect(m_tiWatcher, &QFutureWatcherBase::finished, this,
            &ActionEngine::onTrustedInstallerFinished);

    Q_EMIT started(action.id);
    m_tiWatcher->setFuture(QtConcurrent::run([powershell, arguments] {
        return TrustedInstaller::runFileAndWait(powershell, arguments);
    }));
}

void ActionEngine::logAndClear(bool ok, int exitCode, const QString &output)
{
    QFile log(m_logPath);
    if (log.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream out(&log);
        out << QDateTime::currentDateTime().toString(Qt::ISODate) << "  " << m_runningName
            << "  (" << m_runningId << ")  exit=" << exitCode << '\n';
        if (!output.isEmpty())
            out << output << '\n';
        out << "---\n";
    }
    Q_UNUSED(ok);

    // The script has done its job; the confirmation dialog showed the text, and the log
    // above has the outcome, so nothing is lost with it.
    Scratch::discard(m_scriptPath);
    m_scriptPath.clear();

    m_runningId.clear();
    m_runningName.clear();
}

void ActionEngine::onFinished(int exitCode)
{
    if (!m_process)
        return;

    // DISM, cleanmgr, icacls and powershell's own error text all reach here through one
    // pipe, and the action page prints it verbatim. fromLocal8Bit read it with the ANSI
    // code page while the console wrote it with the OEM one — see console.h.
    const QString output = Console::decode(m_process->readAll()).trimmed();
    const bool ok = exitCode == 0;

    const QString id = m_runningId;
    logAndClear(ok, exitCode, output);

    m_process->deleteLater();
    m_process = nullptr;

    Q_EMIT finished(id, ok, output);
}

void ActionEngine::onTrustedInstallerFinished()
{
    if (!m_tiWatcher)
        return;

    const TrustedInstaller::RunResult r = m_tiWatcher->result();

    bool ok = false;
    int exitCode = -1;
    QString output;

    if (!r.launched) {
        // The TrustedInstaller launch itself failed — the service would not start, the
        // token could not be opened. Its i18n key and Win32 detail are all there is to say.
        output = Locale::tr(r.summaryKey);
        if (!r.detail.isEmpty())
            output += QStringLiteral(" — ") + r.detail;
    } else if (!r.finished) {
        // Launched but still running when the wait ran out. Left to finish on its own.
        output = Locale::tr(r.summaryKey);
    } else {
        ok = r.ok;
        exitCode = int(r.exitCode);
        // The ARB line the script wrote for us, read as UTF-8 exactly as it was written.
        if (!m_resultPath.isEmpty()) {
            QFile file(m_resultPath);
            if (file.open(QIODevice::ReadOnly))
                output = QString::fromUtf8(file.readAll()).trimmed();
        }
        if (output.isEmpty() && !ok)
            output = Locale::tr(QStringLiteral("actions.status.failed"));
    }

    if (!m_resultPath.isEmpty())
        QFile::remove(m_resultPath);
    m_resultPath.clear();

    const QString id = m_runningId;
    logAndClear(ok, exitCode, output);

    m_tiWatcher->deleteLater();
    m_tiWatcher = nullptr;

    Q_EMIT finished(id, ok, output);
}
