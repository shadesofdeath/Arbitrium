// actionengine.h — runs one action, and only one at a time.
//
// The script goes to PowerShell through a file rather than through -Command: the actions
// are multi-line, they contain quotes and Turkish text, and quoting all of that through a
// command line correctly is a losing game. The file comes from scratch.h — a fresh name
// in a directory only administrators can write, because this process is elevated and
// runs whatever the file holds. -NoProfile keeps a user's own profile from changing what
// runs, -NonInteractive makes a prompt an error instead of a hang.
//
// Everything the run prints is captured and appended to actions.log next to the registry
// journal, so an action that went wrong can be read afterwards.
//
// An action marked trustedInstaller runs a different way: it cannot go through a plain
// QProcess, whose child would carry this app's own administrator token, because the keys
// it writes (the Defender service keys) are locked to TrustedInstaller. Such an action is
// handed to TrustedInstaller::runFileAndWait() on a worker thread — the service start it
// waits on can take fifteen seconds and does not belong on the GUI thread — and its output
// comes back through a file both processes can reach rather than through a captured pipe.

#pragma once

#include <QObject>
#include <QString>

class QProcess;
struct Action;

template <typename T>
class QFutureWatcher;
namespace TrustedInstaller {
struct RunResult;
}

class ActionEngine : public QObject
{
    Q_OBJECT

public:
    explicit ActionEngine(QObject *parent = nullptr);

    bool running() const { return m_process != nullptr || m_tiWatcher != nullptr; }

    /// Starts \a action. Does nothing when one is already running.
    void run(const Action &action);

Q_SIGNALS:
    void started(const QString &id);
    void finished(const QString &id, bool ok, const QString &output);

private:
    void runElevated(const Action &action);
    void runAsTrustedInstaller(const Action &action);
    void onFinished(int exitCode);
    void onTrustedInstallerFinished();

    /// Appends one line and the run's output to actions.log, then clears the running state.
    void logAndClear(bool ok, int exitCode, const QString &output);

    QProcess *m_process = nullptr;
    QFutureWatcher<TrustedInstaller::RunResult> *m_tiWatcher = nullptr;
    QString m_runningId;
    QString m_runningName;
    QString m_scriptPath;
    QString m_resultPath;   ///< where a TrustedInstaller run drops its ARB line
    QString m_logPath;
};
