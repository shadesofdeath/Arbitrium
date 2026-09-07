#include "startup.h"
#include "registry.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>

#  include <string>
#  include <vector>
#endif

namespace Startup {
namespace {

const QString RunPath = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString Run32Path = QStringLiteral("Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString ApprovedBase =
    QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\");

/// The approval blob for one entry, in the spelling the catalogue and the tweak engine
/// both use.
///
/// Read through Registry rather than through QSettings, because QSettings decodes a
/// REG_BINARY as UTF-16 text: twelve bytes come back as six, and any byte pair that is
/// not a plain ASCII character comes back as something else entirely. These blobs are
/// twelve bytes with a FILETIME in the tail, which is exactly the shape that destroys —
/// and a blob that reads back wrong never matches the registry again, so every entry the
/// user disabled reappears switched on the next time the app starts.
QString approvedBlob(const QString &hive, const QString &path, const QString &name)
{
    const Registry::Value value = Registry::read(Registry::hiveFromString(hive), path, name);
    return value.exists ? value.data : QString();
}

/// Windows disables an entry by setting bit 0 of the blob's first byte — 2 is enabled,
/// 3 is disabled. No blob at all means nothing has an opinion, and Windows runs it.
bool blobSaysEnabled(const QString &blob)
{
    if (blob.isEmpty())
        return true;
    const QString first = blob.section(QLatin1Char(','), 0, 0).trimmed();
    return (first.toUShort(nullptr, 16) & 1) == 0;
}

#ifdef Q_OS_WIN

const wchar_t *wide(const QString &s)
{
    return reinterpret_cast<const wchar_t *>(s.utf16());
}

/// %VAR% references resolved, the way Windows resolves a REG_EXPAND_SZ command before it
/// runs it. Left as it was when the expansion fails: a command that reads oddly beats
/// one that vanished.
QString expandEnvironment(const QString &s)
{
    const std::wstring w = s.toStdWString();
    const DWORD n = ExpandEnvironmentStringsW(w.c_str(), nullptr, 0);   // with the terminator
    if (n == 0)
        return s;
    std::vector<wchar_t> out(n);
    const DWORD written = ExpandEnvironmentStringsW(w.c_str(), out.data(), n);
    if (written == 0 || written > n)
        return s;
    return QString::fromWCharArray(out.data(), int(written) - 1);
}

struct RunValue
{
    QString name;
    QString command;
};

/// The string values of one Run key, straight from RegEnumValueW.
///
/// Not through QSettings, which this used to go through: QSettings treats `/` in a value
/// name as a group separator and turns `\` into one on the way through, so an entry named
/// after a path — installers do write "C:\Program Files\X\x.exe" as the *name* — came
/// back with its name in pieces, and its approval blob was then looked up, and written,
/// under a name Windows never had. The names here are what the key holds, byte for byte.
///
/// Only REG_SZ and REG_EXPAND_SZ: those are the two Windows runs, and the second is
/// expanded here the way Windows expands it. The default (unnamed) value is skipped; it
/// is not an entry Task Manager lists.
QVector<RunValue> runValues(HKEY root, const QString &path)
{
    QVector<RunValue> values;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, wide(path), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return values;

    // 16383 characters is the documented maximum for a value name; the data buffer
    // starts small and grows to whatever a value turns out to need.
    std::vector<wchar_t> name(16384);
    std::vector<BYTE> data(4096);
    for (DWORD index = 0;;) {
        DWORD nameLength = DWORD(name.size());
        DWORD type = 0;
        DWORD dataLength = DWORD(data.size());
        const LONG status = RegEnumValueW(key, index, name.data(), &nameLength, nullptr,
                                          &type, data.data(), &dataLength);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_MORE_DATA) {
            // The data did not fit: grow, and ask for the same index again.
            data.resize(size_t(dataLength) + sizeof(wchar_t));
            continue;
        }
        ++index;
        if (status != ERROR_SUCCESS || nameLength == 0)
            continue;
        if (type != REG_SZ && type != REG_EXPAND_SZ)
            continue;

        RunValue value;
        value.name = QString::fromWCharArray(name.data(), int(nameLength));

        // Bounded by the length the registry reported, then trimmed of terminators:
        // nothing obliges a registry string to carry one, and reading up to the first
        // NUL would run past the buffer on the ones that do not.
        int chars = int(dataLength / sizeof(wchar_t));
        const auto *text = reinterpret_cast<const wchar_t *>(data.data());
        while (chars > 0 && text[chars - 1] == L'\0')
            --chars;
        value.command = QString::fromWCharArray(text, chars);
        if (type == REG_EXPAND_SZ)
            value.command = expandEnvironment(value.command);
        values.append(value);
    }

    RegCloseKey(key);
    return values;
}

void collectRun(const QString &hive, const QString &runPath, const QString &approvedKey,
                const QString &source, QVector<Entry> *out)
{
    const HKEY root = hive == QLatin1String("HKCU") ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
    const QVector<RunValue> values = runValues(root, runPath);
    for (const RunValue &value : values) {
        Entry entry;
        entry.name = value.name;
        entry.command = value.command;
        entry.source = source;
        entry.approvedHive = hive;
        entry.approvedPath = ApprovedBase + approvedKey;
        entry.approvedValue = value.name;

        entry.currentBlob = approvedBlob(hive, entry.approvedPath, value.name);
        entry.enabled = blobSaysEnabled(entry.currentBlob);

        out->append(entry);
    }
}

void collectFolder(const QString &hive, const QString &folder, const QString &sourceKey,
                   QVector<Entry> *out)
{
    const QFileInfoList files = QDir(folder).entryInfoList(
        {QStringLiteral("*.lnk"), QStringLiteral("*.exe"), QStringLiteral("*.bat"),
         QStringLiteral("*.cmd")},
        QDir::Files);

    for (const QFileInfo &file : files) {
        Entry entry;
        entry.name = file.completeBaseName();
        entry.command = QDir::toNativeSeparators(file.absoluteFilePath());
        entry.sourceKey = sourceKey;
        entry.approvedHive = hive;
        entry.approvedPath = ApprovedBase + QStringLiteral("StartupFolder");
        entry.approvedValue = file.fileName();

        entry.currentBlob = approvedBlob(hive, entry.approvedPath, entry.approvedValue);
        entry.enabled = blobSaysEnabled(entry.currentBlob);

        out->append(entry);
    }
}

#endif   // Q_OS_WIN

} // namespace

QString enabledBlob()
{
    return QStringLiteral("02,00,00,00,00,00,00,00,00,00,00,00");
}

QString disabledBlob()
{
    // Windows stamps the disable time into the last eight bytes; zeroes are accepted and
    // read back as "disabled, time unknown".
    return QStringLiteral("03,00,00,00,00,00,00,00,00,00,00,00");
}

QVector<Entry> enumerate()
{
    QVector<Entry> entries;

#ifdef Q_OS_WIN
    collectRun(QStringLiteral("HKCU"), RunPath, QStringLiteral("Run"),
               QStringLiteral("HKCU"), &entries);
    collectRun(QStringLiteral("HKLM"), RunPath, QStringLiteral("Run"),
               QStringLiteral("HKLM"), &entries);
    collectRun(QStringLiteral("HKLM"), Run32Path, QStringLiteral("Run32"),
               QStringLiteral("HKLM · 32 bit"), &entries);

    const QString userStartup =
        QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation)
        + QStringLiteral("/Startup");
    collectFolder(QStringLiteral("HKCU"), userStartup,
                  QStringLiteral("startup.baslangicKlasoru"), &entries);

    const QString commonStartup = qEnvironmentVariable("ProgramData")
                                  + QStringLiteral("/Microsoft/Windows/Start Menu/Programs/StartUp");
    collectFolder(QStringLiteral("HKLM"), commonStartup,
                  QStringLiteral("startup.baslangicKlasoruTumKullanicilar"), &entries);
#endif

    return entries;
}

} // namespace Startup
