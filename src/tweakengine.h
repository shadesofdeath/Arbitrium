// tweakengine.h — reads and applies the catalogue against the live registry.
//
// Reading happens at startup so every switch shows what the machine actually does.
// Writing happens only when the user presses "Uygula", one value per tweak, and every
// write that lands is journalled so the previous contents are recoverable even if a
// tweak's documented "off" value is not what this machine had.

#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QVector>

struct RegistryEntry;
struct Tweak;

class TweakEngine : public QObject
{
    Q_OBJECT

public:
    explicit TweakEngine(QObject *parent = nullptr);

    /// Which option every tweak in the catalogue is sitting at, keyed by tweak id.
    QHash<QString, int> readAll() const;

    /// The option whose data the machine matches, or the tweak's default when it matches
    /// none — a machine set to something the catalogue never offered reads as untouched
    /// rather than as an arbitrary position.
    int currentOption(const Tweak &tweak) const;

    /// Convenience for the switch case: option 1 is "on".
    bool isApplied(const Tweak &tweak) const;

    struct Outcome
    {
        QString id;
        bool ok = false;
        bool elevationRequired = false;
        QString error;
    };

    /// Writes each tweak to the requested option index. One outcome per request.
    QVector<Outcome> apply(const QVector<QPair<const Tweak *, int>> &requests);

    /// One line of the journal: a value this app wrote, and what was there before.
    struct JournalEntry
    {
        QDateTime at;
        QString tweakId;
        QString tweakName;
        QString hive;
        QString path;
        QString value;
        bool existed = false;      ///< the value was there before this write
        bool keyExisted = false;
        QString previousType;
        QString previousData;
        /// The REG_* constant behind a BINARY previousType — REG_BINARY itself, or the
        /// REG_NONE / short REG_DWORD that `type` can only call binary; see
        /// Registry::Value::nativeType. 0 for the other types, and in older journals.
        quint32 previousNativeType = 0;
        QString desired;           ///< what this app wrote
        /// The apply() call this line was written by. Lines of one batch stand or fall
        /// together where a whole key went: a value written inside a key that the same
        /// apply deleted cannot be put back on its own. Empty in journals written before
        /// the field existed, and such a line counts as a batch of its own.
        QString batch;
    };

    /// The journal, newest first. \a limit caps how many are returned, 0 for all. Lines
    /// whose hive or previous type is not one this app writes are left out: the file is
    /// user-writable, and a line the engine would refuse to revert is not worth a row.
    QVector<JournalEntry> history(int limit = 0) const;

    /// Whether revert() would take \a entry, with the reason in \a reason when it would
    /// not. The Log page asks this to grey a row out; revert() asks it before writing.
    /// Refuses a line that deleted a whole key, a line whose value lived in a key the
    /// same batch deleted (see JournalEntry::batch), and a line whose hive or type the
    /// engine does not recognise.
    bool canRevert(const JournalEntry &entry, QString *reason = nullptr) const;

    /// Puts one journal entry back: writes the previous data, or removes the value when
    /// there was none. This is the only way back for a machine whose catalogue entry has
    /// since changed — the journal remembers the value, the catalogue only remembers the
    /// position it meant.
    bool revert(const JournalEntry &entry, QString *error = nullptr);

    static bool isElevated();

    /// Restarts the app through the UAC prompt, with the command line it was started
    /// with, so `--shell`, `--theme` and the rest survive. Returns false if the user
    /// declines.
    static bool relaunchElevated();

    QString journalPath() const { return m_journalPath; }

private:
    /// What one registry value (or scheduled task) held at one moment. Doubles as the
    /// snapshot currentOption() compares options against and as the record of what a
    /// value held the very first time this app touched it.
    struct Original
    {
        QString hive;              ///< the target this record describes — a journal
        QString path;              ///< line is trusted for exactly this value and no
        QString value;             ///< other, whatever index the catalogue has it at now
        bool existed = false;      ///< the value was there before this app first wrote it
        bool keyExisted = false;   ///< …and so was the key holding it
        QString type;
        QString data;
        quint32 nativeType = 0;    ///< see Registry::Value::nativeType
    };

    /// Reads \a entry from the machine: one registry read (plus a key lookup when the
    /// value is absent), or one Task Scheduler query.
    static Original snapshot(const RegistryEntry &entry);

    /// True when \a state is what a position that asks for \a want looks like — the
    /// sentinels and the binary canonicalisation included. Pure comparison, no I/O.
    static bool matches(const RegistryEntry &entry, const Original &state, const QString &want);

    /// True when \a state — the journal's record of what this machine held before the
    /// app first wrote entry \a index of \a tweak — is itself one of the tweak's
    /// non-default positions, and so must not be written back as "the default".
    static bool readsAsNonDefault(const Tweak &tweak, int index, const Original &state);

    /// Appends one journal line, and — because the file is only read back at startup —
    /// folds \a before into m_originals at the same time.
    ///
    /// \a before is handed in rather than read here: apply() snapshots every value a
    /// tweak owns before it writes any of them. Reading it at this point recorded entry
    /// *i* after entries 0…i-1 had already landed, which for the twenty-odd tweaks whose
    /// first entry deletes the key the rest live in meant journalling "there was nothing
    /// here" about values this app had just destroyed.
    void journal(const Tweak &tweak, int index, const RegistryEntry &entry,
                 const QString &desired, const Original &before, const QString &batch);
    void loadOriginals();

    /// Remembers that \a batch deleted the key at \a hive / \a path, for canRevert().
    void noteKeyDelete(const QString &batch, const QString &hive, const QString &path);

    QString m_journalPath;
    QHash<QString, Original> m_originals;

    /// The whole keys each batch deleted, as (normalised hive, normalised path), keyed
    /// by batch id. Built from the file at startup and kept current by journal().
    QHash<QString, QVector<QPair<QString, QString>>> m_keyDeletes;
};
