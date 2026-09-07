// scratch.h — where this process puts the files it generates for another program to run.
//
// Every runner in the app writes a PowerShell script and then launches powershell.exe on
// it, and this process is always elevated. Until now those scripts lived in %APPDATA%,
// which every unelevated process of the same user can write to: swap the file between
// the write and the launch and the swapped-in text runs as administrator. UAC is not a
// security boundary in Microsoft's book, but a tool whose whole purpose is registry
// hygiene should not be the bridge across it.
//
// So the scripts go under %ProgramData%\Arbitrium\run, a directory this module creates
// with a DACL that lets only Administrators and SYSTEM in, checks the owner of when it
// already exists (ProgramData lets any user create a subfolder, and the creator owns
// it), and refuses when it turns out to be a reparse point. Each script gets a fresh
// random name and is created with CREATE_NEW semantics, so a file that is already there
// is an error rather than something to overwrite.
//
// A build that is not elevated (ARBITRIUM_ASINVOKER, for screenshots) cannot write to
// ProgramData and has nothing to protect; it falls back to the per-user local data dir.

#pragma once

#include <QString>

namespace Scratch {

/// The directory described above, created on first use. Empty on failure, with the
/// reason in \a error.
QString directory(QString *error = nullptr);

/// Writes \a script as UTF-8 with a BOM (PowerShell 5 reads a file without one as the
/// system codepage) to a new file named `<stem>-<random>.ps1` under directory().
/// Returns the absolute path, or an empty string with \a error set.
QString writeScript(const QString &stem, const QString &script, QString *error = nullptr);

/// Removes a file writeScript() produced. Best effort; a leftover is not a fault.
void discard(const QString &path);

} // namespace Scratch
