// sysinfo.h — read-only facts about the machine, for the Genel Bakış screen.
//
// Everything here is gathered with plain Win32 calls and registry reads. Nothing is
// written, no elevation is required, and a value that cannot be determined comes back
// as "—" rather than as a guess.
//
// A handful of facts (activation state, last restore point, last successful update)
// are only reachable through CIM, so they are fetched asynchronously by SystemProbe
// and delivered later via updated().

#pragma once

#include <QObject>
#include <QPair>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace SysInfo {

struct Facts
{
    // Sistem
    QString osName          = QStringLiteral("—");   ///< "Windows 11 Pro"
    QString version         = QStringLiteral("—");   ///< "24H2 · 26100.4202"
    QString installDate     = QStringLiteral("—");   ///< "12.03.2025"
    QString lastUpdate      = QStringLiteral("—");   ///< "12.08.2026"
    QString activation      = QStringLiteral("—");   ///< "Dijital lisans"
    QString secureBoot      = QStringLiteral("—");   ///< "Açık" / "Kapalı"
    QString tpm             = QStringLiteral("—");   ///< "2.0" / "Yok"

    // Kullanıcı
    QString userName        = QStringLiteral("—");
    QString accountType     = QStringLiteral("—");   ///< "Yerel · Yönetici"
    QString computerName    = QStringLiteral("—");
    QString microsoftAccount= QStringLiteral("—");   ///< "Bağlı" / "Bağlı değil"
    QString activePolicies  = QStringLiteral("—");

    // Donanım
    QString cpu             = QStringLiteral("—");   ///< "Ryzen 7 7800X3D · 8C/16T"
    QString memory          = QStringLiteral("—");   ///< "32 GB DDR5-6000"
    /// The adapter in `adapters` that is driving the desktop, as one line. Kept so anything
    /// that reads Facts still gets a summary, and derived from a single entry of that list
    /// so it can never name one card while `graphicsDriver` describes another.
    QString gpu             = QStringLiteral("—");   ///< "RTX 4070 · 12 GB"
    QString storage         = QStringLiteral("—");   ///< "NVMe 2 TB · 1.24 TB boş"
    QString motherboard     = QStringLiteral("—");
    QString bios            = QStringLiteral("—");   ///< "1.82 · UEFI"

    // Oturum
    QString uptime          = QStringLiteral("—");   ///< "6 sa 18 dk"
    QString lastBoot        = QStringLiteral("—");   ///< "Bugün 08:03"
    QString lastLogon       = QStringLiteral("—");
    QString pendingRestart  = QStringLiteral("—");   ///< "Yok" / "Var"
    QString lastRestorePoint= QStringLiteral("—");   ///< "Bugün, 14:32"

    // Ekran
    QString displayCount    = QStringLiteral("—");
    QString resolution      = QStringLiteral("—");   ///< "2560×1440 @ 165 Hz"
    QString colorDepth      = QStringLiteral("—");
    QString dpiScale        = QStringLiteral("—");   ///< "%150"
    /// The driver of the same adapter `gpu` names — see the note there.
    QString graphicsDriver  = QStringLiteral("—");

    // Ekran bağdaştırıcıları — one entry per display adapter, every adapter the machine
    // has. All four fields of an entry are read from that one adapter's own registry
    // subkey, which is the whole point of the struct: 0.9.10 took the name from
    // EnumDisplayDevicesW and the driver version from a hardcoded "…\0000" subkey, so on a
    // hybrid laptop the Hardware block named the Intel card while the Display block
    // reported NVIDIA's driver version. Keeping the fields together makes that impossible
    // rather than merely unlikely.
    struct Adapter
    {
        QString name;            ///< "NVIDIA GeForce RTX 5070 Laptop GPU"
        QString memory;          ///< "8 GB" — empty when the adapter reports no VRAM
        QString driver;          ///< "32.0.15.9620 · 4-12-2026" — empty when unknown
        bool active = false;     ///< drives the desktop right now
    };
    /// The adapter driving the desktop sorts first; see SysInfo's displayAdapters().
    QVector<Adapter> adapters;

    // Ağ
    QString adapter         = QStringLiteral("—");
    QString ipv4            = QStringLiteral("—");
    QString linkSpeed       = QStringLiteral("—");
    QString dnsServer       = QStringLiteral("—");
    QString domain          = QStringLiteral("—");

    // Güç
    QString powerSource     = QStringLiteral("—");   ///< "Şebeke" / "Pil"
    QString battery         = QStringLiteral("—");
    QString powerPlan       = QStringLiteral("—");

    // Güvenlik
    QString defender        = QStringLiteral("—");
    QString firewall        = QStringLiteral("—");
    QString smartScreen     = QStringLiteral("—");
    QString coreIsolation   = QStringLiteral("—");
    QString virtualization  = QStringLiteral("—");

    // Depolama — one row per fixed volume. `used` is 0…1 so the row can draw a bar;
    // everything the row shows as text is already in `detail`.
    struct Volume
    {
        QString name;     ///< "C:"
        QString detail;   ///< "NTFS · 953 GB · 378 GB boş"
        qreal used = 0.0;
    };
    QVector<Volume> volumes;

    // Bellenim
    QString manufacturer    = QStringLiteral("—");
    QString model           = QStringLiteral("—");
    QString biosVendor      = QStringLiteral("—");
    QString biosDate        = QStringLiteral("—");
    QString smbios          = QStringLiteral("—");
    QString bootMode        = QStringLiteral("—");   ///< "UEFI" / "Eski (BIOS)"

    // İşlemci ayrıntısı
    QString cpuVendor       = QStringLiteral("—");
    QString cpuBaseClock    = QStringLiteral("—");
    QString cpuArchitecture = QStringLiteral("—");
    QString cpuVirtualization= QStringLiteral("—");

    // Bellek ayrıntısı
    QString memoryInUse     = QStringLiteral("—");
    QString memoryFree      = QStringLiteral("—");
    QString pageFile        = QStringLiteral("—");
    QString memorySlots     = QStringLiteral("—");

    // Yazılım
    QString installedPrograms = QStringLiteral("—");
    QString startupEntries  = QStringLiteral("—");
    QString dotNet          = QStringLiteral("—");
    QString powerShell      = QStringLiteral("—");
    QString defaultBrowser  = QStringLiteral("—");

    // Zaman & bölge
    QString timeZone        = QStringLiteral("—");
    QString ntpServer       = QStringLiteral("—");
    QString locale          = QStringLiteral("—");
    QString keyboardLayout  = QStringLiteral("—");

    // Süreçler
    QString processCount    = QStringLiteral("—");
    QString threadCount     = QStringLiteral("—");
    QString handleCount     = QStringLiteral("—");
    QString idleTime        = QStringLiteral("—");

    // Ek alanlar
    QString buildBranch     = QStringLiteral("—");
    QString editionId       = QStringLiteral("—");
    QString virtualDesktop  = QStringLiteral("—");
    QString ipv6            = QStringLiteral("—");
    QString gateway         = QStringLiteral("—");
    QString adapterCount    = QStringLiteral("—");
    QString profilePath     = QStringLiteral("—");
    QString macAddress      = QStringLiteral("—");
    QString windowsDir      = QStringLiteral("—");
    QString systemDrive     = QStringLiteral("—");

    // Title bar / header. Language-independent only — see titleBarSummary() below.
    QString titleBarSummary = QStringLiteral("—");   ///< "Windows 11 Pro · 26100.4202"
    bool elevated = false;
};

/// Whether collect() goes back to the machine or answers from what it already read.
enum class Refresh { No, Yes };

/// Everything that is available synchronously, as finished sentences in the current
/// language.
///
/// The machine is read once, on the first call, and the raw readings — numbers, flags,
/// dates, the strings Windows wrote — are kept for the life of the process; every later
/// call only formats and translates them again. That is what a language switch needs and
/// all it needs, and the reads are not all cheap: the two Policies trees to depth three,
/// every Uninstall entry, tbs.dll, NetUserGetInfo, and QStorageInfo::mountedVolumes(),
/// which on a machine with a stale mapped drive waits out the SMB timeout. Refresh::Yes
/// is for a caller that actually wants the machine read again. Not thread-safe: the
/// cache is process-wide and this is called from the GUI thread only.
Facts collect(Refresh refresh = Refresh::No);

/// The title bar's line, with the elevation word in the language that is in use right now.
/// Facts are probed once at startup and the language can change afterwards, so this is
/// composed on demand rather than stored.
QString titleBarSummary(const Facts &f);

/// "Yönetici" / "Standart", in the current language.
QString elevationLabel(bool elevated);

/// This machine's Windows build, e.g. 26200. Read once, from the registry, because the
/// catalogue needs it before anything else is up: a tweak that a given build ignores has
/// no business offering itself as a switch.
int buildNumber();

/// Formats a timestamp the way the design does: "Bugün 08:03", "Dün 22:10",
/// otherwise "12.03.2025 08:03". Pass \a withComma for the "Bugün, 14:32" variant.
QString friendlyDateTime(const QDateTime &dt, bool withComma = false);

/// "6 sa 18 dk" — recomputed on demand because it ticks while the app is open.
QString uptimeString();

/// Live process / thread / handle counts and idle time, refreshed on every sample.
struct LiveCounters
{
    QString processes = QStringLiteral("—");
    QString threads   = QStringLiteral("—");
    QString handles   = QStringLiteral("—");
    QString idle      = QStringLiteral("—");
};
LiveCounters liveCounters();

/// Fills in the CIM-only facts in the background.
class Probe : public QObject
{
    Q_OBJECT

public:
    explicit Probe(QObject *parent = nullptr);

    void start();

    /// Re-emits resolved() in the interface's current language from the answer the one
    /// PowerShell run already returned. A language change re-reads SysInfo::collect(),
    /// which cannot fill activation, the restore point or the last update — those come
    /// only from here — so this replays them onto the fresh struct. Does nothing before
    /// the run lands.
    void retranslate();

Q_SIGNALS:
    /// \a activation, \a restorePoint and \a lastUpdate are empty when unavailable.
    void resolved(const QString &activation, const QString &restorePoint, const QString &lastUpdate);

private:
    /// Turns one parsed answer into the three translated strings and emits resolved().
    void emitFrom(const QJsonObject &o);

    bool m_started = false;
    QJsonObject m_output;   ///< the last successful answer, kept for retranslate()
};

} // namespace SysInfo
