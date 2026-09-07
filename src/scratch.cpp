#include "scratch.h"
#include "registry.h"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>

#include <string>

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

namespace {

QString lastErrorText(const QString &what, DWORD code)
{
    return QStringLiteral("%1 (Win32 error %2)").arg(what).arg(code);
}

QString programData()
{
    PWSTR raw = nullptr;
    QString result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw)
        result = QString::fromWCharArray(raw);
    if (raw)
        CoTaskMemFree(raw);
    return result;
}

/// Administrators and SYSTEM, full control, inherited by everything created below, and
/// protected so that nothing inherited from ProgramData — which lets every user create
/// folders in it — reaches in.
const wchar_t *const AdminOnlySddl = L"D:PAI(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";

bool isAdministratorsOrSystem(PSID sid)
{
    if (!sid)
        return false;
    BYTE known[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof known;
    if (CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, known, &size) && EqualSid(sid, known))
        return true;
    size = sizeof known;
    return CreateWellKnownSid(WinLocalSystemSid, nullptr, known, &size) && EqualSid(sid, known);
}

/// Turns SeTakeOwnershipPrivilege on for this process. An elevated administrator holds
/// it disabled; without it a directory somebody else owns and has locked us out of
/// cannot be taken back.
void enableTakeOwnership()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(nullptr, SE_TAKE_OWNERSHIP_NAME, &tp.Privileges[0].Luid))
        AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
}

/// Creates one directory level with the admin-only DACL, or — when it already exists —
/// accepts it only once it is a plain directory (not a reparse point) that Administrators
/// or SYSTEM own, taking ownership when it is not, and re-asserts the DACL on it. Every
/// path out of here either leaves a directory only administrators can write to, or fails.
bool ensureProtected(const QString &path, QString *error)
{
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(AdminOnlySddl, SDDL_REVISION_1,
                                                              &descriptor, nullptr)) {
        if (error)
            *error = lastErrorText(QStringLiteral("security descriptor"), GetLastError());
        return false;
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL dacl = nullptr;
    GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted);

    const auto fail = [&](const QString &what, DWORD code) {
        if (error)
            *error = lastErrorText(what + QStringLiteral(": ") + path, code);
        LocalFree(descriptor);
        return false;
    };

    // A reparse point where the directory should be — a junction somebody planted so the
    // scripts land wherever they chose — is unlinked, never followed. RemoveDirectoryW on
    // a junction removes the link and leaves its target alone.
    DWORD attributes = GetFileAttributesW(native.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (!RemoveDirectoryW(native.c_str()))
            return fail(QStringLiteral("reparse point in the way"), GetLastError());
        attributes = INVALID_FILE_ATTRIBUTES;
    }

    SECURITY_ATTRIBUTES attrs{};
    attrs.nLength = sizeof attrs;
    attrs.lpSecurityDescriptor = descriptor;
    if (CreateDirectoryW(native.c_str(), &attrs)) {
        LocalFree(descriptor);
        return true;
    }
    const DWORD createError = GetLastError();
    if (createError != ERROR_ALREADY_EXISTS)
        return fail(QStringLiteral("cannot create"), createError);

    attributes = GetFileAttributesW(native.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)
        || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return fail(QStringLiteral("not a plain directory"), GetLastError());

    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR existing = nullptr;
    DWORD rc = GetNamedSecurityInfoW(native.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                                     &owner, nullptr, nullptr, nullptr, &existing);
    const bool ours = rc == ERROR_SUCCESS && isAdministratorsOrSystem(owner);
    if (existing)
        LocalFree(existing);

    if (!ours) {
        enableTakeOwnership();
        BYTE administrators[SECURITY_MAX_SID_SIZE];
        DWORD size = sizeof administrators;
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, administrators, &size))
            return fail(QStringLiteral("administrators SID"), GetLastError());
        rc = SetNamedSecurityInfoW(const_cast<LPWSTR>(native.c_str()), SE_FILE_OBJECT,
                                   OWNER_SECURITY_INFORMATION, administrators, nullptr,
                                   nullptr, nullptr);
        if (rc != ERROR_SUCCESS)
            return fail(QStringLiteral("cannot take ownership"), rc);
    }

    // Re-asserted every time, not only when ownership changed: it is one call, and it is
    // what turns "we own it" into "nobody else can write to it".
    rc = SetNamedSecurityInfoW(const_cast<LPWSTR>(native.c_str()), SE_FILE_OBJECT,
                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                               nullptr, nullptr, dacl, nullptr);
    if (rc != ERROR_SUCCESS)
        return fail(QStringLiteral("cannot set permissions"), rc);

    LocalFree(descriptor);
    return true;
}

QString resolveDirectory(QString *error)
{
    if (!Registry::isElevated()) {
        // Nothing to protect: a process that is not an administrator runs its scripts
        // with the same token every other process of this user has.
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                            + QStringLiteral("/run");
        if (!QDir().mkpath(dir)) {
            if (error)
                *error = QStringLiteral("cannot create ") + dir;
            return QString();
        }
        return dir;
    }

    const QString base = programData();
    if (base.isEmpty()) {
        if (error)
            *error = QStringLiteral("ProgramData location unavailable");
        return QString();
    }
    const QString app = base + QStringLiteral("\\Arbitrium");
    const QString run = app + QStringLiteral("\\run");
    // Both levels: a user-owned parent could rename a protected child away and put its
    // own in its place between one script and the next.
    if (!ensureProtected(app, error) || !ensureProtected(run, error))
        return QString();
    return QDir::fromNativeSeparators(run);
}

} // namespace

namespace Scratch {

QString directory(QString *error)
{
    // Once per process. After the first success only administrators can change the
    // directory's permissions, so the answer holds for as long as this process runs.
    static QString cached;
    static QString cachedError;
    if (cached.isEmpty() && cachedError.isEmpty())
        cached = resolveDirectory(&cachedError);
    if (cached.isEmpty() && error)
        *error = cachedError;
    return cached;
}

QString writeScript(const QString &stem, const QString &script, QString *error)
{
    const QString dir = directory(error);
    if (dir.isEmpty())
        return QString();

    QString safeStem = stem;
    safeStem.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")), QStringLiteral("_"));
    if (safeStem.isEmpty())
        safeStem = QStringLiteral("script");

    const QString path = dir + QLatin1Char('/') + safeStem + QLatin1Char('-')
                         + QString::number(QRandomGenerator::system()->generate64(), 16)
                         + QStringLiteral(".ps1");

    // NewOnly is CREATE_NEW: a file that somehow already carries this name is a failure,
    // never something to truncate and reuse.
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        if (error)
            *error = file.errorString() + QStringLiteral(": ") + path;
        return QString();
    }
    const QByteArray body = "\xEF\xBB\xBF" + script.toUtf8() + '\n';
    const bool written = file.write(body) == body.size() && file.flush();
    const QString reason = file.errorString();
    file.close();
    if (!written || file.error() != QFile::NoError) {
        QFile::remove(path);
        if (error)
            *error = reason + QStringLiteral(": ") + path;
        return QString();
    }
    return path;
}

void discard(const QString &path)
{
    if (!path.isEmpty())
        QFile::remove(path);
}

} // namespace Scratch
