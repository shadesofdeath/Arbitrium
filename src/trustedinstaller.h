// trustedinstaller.h — launch a program, or open a file, with the TrustedInstaller token.
//
// TrustedInstaller is the account Windows keeps for servicing itself. It owns the files
// and registry keys that even an administrator is refused until they first take ownership
// of them — which is what the Sahiplik feature does, one path at a time. Running a program
// under that account is the other way in: a shell, an editor, a registry tool that can
// already read and write all of it, without changing a single permission first.
//
// The technique is parent-process inheritance, the same one NSudo and PowerRun use. Start
// the TrustedInstaller service, then create the new process with the TrustedInstaller
// process named as its parent through a STARTUPINFOEX attribute list. A child inherits its
// parent's primary token, so it comes up as TrustedInstaller. Nothing is written anywhere
// on the machine to make this happen; the elevated token Arbitrium already runs with is
// what makes it allowed, and a standard token cannot do it at all.
//
// Nothing in this file touches the interface, and nothing here translates: the outcome
// comes back as an i18n key, and the page turns it into words on its own thread. That is
// what lets the page run launch() through QtConcurrent — the service start is polled for
// up to fifteen seconds, and the PATH search can stall on a mapped drive that is not
// answering, neither of which belongs on the GUI thread.

#pragma once

#include <QString>

namespace TrustedInstaller {

struct Result
{
    bool ok = false;
    quint32 pid = 0;      ///< the launched process id, when ok
    QString program;      ///< the file that was started: what resolve() made of the target
    QString summaryKey;   ///< i18n key of the one-line outcome, for the status bar and the row
    QString detail;       ///< the Win32 step that failed and its message, when not ok
};

/// The outcome of runFileAndWait(): whether the process was created, whether it exited
/// before the timeout, and its exit code when it did.
struct RunResult
{
    bool ok = false;         ///< launched, ran to completion, and exited zero
    bool launched = false;   ///< the process was created
    bool finished = false;   ///< it exited before the timeout elapsed
    quint32 exitCode = 0xFFFFFFFFu;
    QString program;         ///< the file that was started
    QString summaryKey;      ///< i18n key of the failure, when it did not launch or timed out
    QString detail;          ///< the Win32 step that failed and its message
};

/// Runs an executable under the TrustedInstaller account and waits for it to exit,
/// windowless. Where launch() is fire-and-forget for an interactive program, this is for a
/// script the app must see through — it blocks until the process ends or \a timeoutMs
/// elapses, and reports the exit code. \a program must be an executable (a script goes
/// through powershell.exe named here as the program, with the file in \a arguments).
///
/// Output is deliberately not captured: a script with something to report writes it to a
/// file both this elevated process and the TrustedInstaller child can reach — the
/// administrators-and-SYSTEM directory Scratch::directory() hands out is exactly such a
/// place. Windows only. Blocks for as long as the service takes to come up plus the whole
/// run; call it from a worker thread.
RunResult runFileAndWait(const QString &program, const QString &arguments,
                         int timeoutMs = 300000);

/// Launches \a program under the TrustedInstaller account. An executable (.exe/.com/.scr)
/// is started directly; anything else — a script, a document, an installer — is opened
/// through the shell as a child of a TrustedInstaller cmd, so it runs in whatever handler
/// its type is associated with, also as TrustedInstaller. \a workingDir defaults to the
/// target's own folder. Windows only.
///
/// Blocks, for as long as the service takes to come up; call it from a worker thread.
/// Safe there: it reads its arguments and the machine, and nothing of the page's.
Result launch(const QString &program, const QString &arguments = QString(),
              const QString &workingDir = QString());

/// The file \a program names: itself when it exists; for a bare name with no folder in
/// it, what a careful shell would run — System32, the Windows folder and then the absolute
/// entries of PATH, with .exe assumed when no extension is given, then the machine-wide
/// App Paths registry (HKLM), which is how "code" or "chrome" resolve without being on
/// PATH. Never the current directory, never this executable's own folder, never a
/// relative PATH entry and never the per-user App Paths: this process is elevated, and
/// each of those is a place an unelevated process of the same user can put a file.
/// Empty when nothing is found. launch() goes through this, so the target field takes
/// "notepad" as well as a path. Blocks like launch() does when PATH holds a dead drive.
QString resolve(const QString &program);

/// True when this can work at all: Windows, and an elevated token. The page dims its
/// controls and says why when it is false — a standard token cannot reach TrustedInstaller
/// however the launch is phrased.
bool available();

} // namespace TrustedInstaller
