#include "tweakengine.h"
#include "i18n.h"

#include "catalog.h"
#include "migration.h"
#include "registry.h"
#include "services.h"
#include "tasks.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <string>
#include <utility>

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

namespace {

bool isDelete(const QString &data)
{
    return data.compare(Registry::DeleteSentinel, Qt::CaseInsensitive) == 0;
}

bool isDeleteKey(const QString &data)
{
    return data.compare(Registry::DeleteKeySentinel, Qt::CaseInsensitive) == 0;
}

/// A hive as the originals map and the key-delete index spell it: the registry hives by
/// number, so "HKLM" and "HKEY_LOCAL_MACHINE" read as one, the task pseudo-hive by name.
QString hiveKey(const QString &hive)
{
    if (Tasks::isTaskEntry(hive))
        return Tasks::Hive;
    return QString::number(int(Registry::hiveFromString(hive)));
}

/// A key path as the registry compares it: case-insensitive, no separator at either end.
QString normalisedPath(const QString &path)
{
    QString out = path.trimmed().toLower();
    while (out.startsWith(QLatin1Char('\\')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('\\')))
        out.chop(1);
    return out;
}

/// Key for one value of one tweak in the originals map.
///
/// The target is part of the key, not the entry's index in `reg`. A record describes
/// what one particular value held, and when the catalogue reshapes a tweak's array the
/// record must not follow the index onto some other value — it used to, and a restore
/// then wrote one entry's old data and type into whatever now sat at that position.
QString originalKey(const QString &tweakId, const QString &hive, const QString &path,
                    const QString &value)
{
    return tweakId + QLatin1Char('#') + hiveKey(hive) + QLatin1Char('#') + normalisedPath(path)
           + QLatin1Char('#') + value.toLower();
}

/// The six names Registry::read() produces, and the only ones Registry::write() takes.
bool knownRegistryType(const QString &type)
{
    const QString upper = type.toUpper();
    return upper == QLatin1String("SZ") || upper == QLatin1String("EXPAND_SZ")
           || upper == QLatin1String("MULTI_SZ") || upper == QLatin1String("DWORD")
           || upper == QLatin1String("QWORD") || upper == QLatin1String("BINARY");
}

/// Whether a journal line is one this app could have written and can act on.
///
/// The file lives in %APPDATA%, which any process of the same user can edit, and
/// revert() runs as administrator. A line naming a hive the engine never writes, or a
/// previous type it never records, did not come from the engine, and is refused rather
/// than interpreted. A line for a value that did not exist carries no type — read()
/// leaves it empty — and none is required of it, since nothing is written from it.
bool trustedRecord(const QString &hive, bool existed, const QString &previousType)
{
    if (Tasks::isTaskEntry(hive))
        return !existed || Tasks::isTaskEntry(previousType);
    if (Registry::hiveFromString(hive) == Registry::Hive::Invalid)
        return false;
    return !existed || knownRegistryType(previousType);
}

/// The service an entry configures, or an empty string: `Start` or `DelayedAutostart`
/// directly under HKLM\SYSTEM\CurrentControlSet\Services\<name> — exactly one component
/// after Services, so a value in a service's Parameters subkey does not count.
QString serviceOf(const QString &hive, const QString &path, const QString &value)
{
    if (Registry::hiveFromString(hive) != Registry::Hive::HKLM)
        return {};
    if (value.compare(QLatin1String("Start"), Qt::CaseInsensitive) != 0
        && value.compare(QLatin1String("DelayedAutostart"), Qt::CaseInsensitive) != 0)
        return {};
    const QStringList parts = path.trimmed().split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    if (parts.size() != 4
        || parts.at(0).compare(QLatin1String("SYSTEM"), Qt::CaseInsensitive) != 0
        || parts.at(1).compare(QLatin1String("CurrentControlSet"), Qt::CaseInsensitive) != 0
        || parts.at(2).compare(QLatin1String("Services"), Qt::CaseInsensitive) != 0)
        return {};
    return parts.at(3);
}

/// Tells the service control manager about a start type the registry now holds — see
/// Services::syncStartType. A refusal is logged, not reported: the registry write stands
/// and takes effect at the next boot, so the tweak did land.
void syncService(const QString &name)
{
    QString error;
    if (!Services::syncStartType(name, &error))
        qWarning("service %s: start type written, but the SCM was not told: %s",
                 qUtf8Printable(name), qUtf8Printable(error));
}

#ifdef Q_OS_WIN
/// One argument, quoted the way CommandLineToArgvW undoes it: wrapped in double quotes
/// when it holds a space, a tab or a quote; an embedded quote escaped with a backslash,
/// and the backslashes that run into a quote (or the closing one) doubled so they stay
/// literal. Anything else passes through untouched.
QString quoteArgument(const QString &arg)
{
    if (!arg.isEmpty() && !arg.contains(QLatin1Char(' ')) && !arg.contains(QLatin1Char('\t'))
        && !arg.contains(QLatin1Char('"')))
        return arg;

    QString out = QStringLiteral("\"");
    int backslashes = 0;
    for (const QChar c : arg) {
        if (c == QLatin1Char('\\')) {
            ++backslashes;
            continue;
        }
        if (c == QLatin1Char('"')) {
            out += QString(backslashes * 2 + 1, QLatin1Char('\\'));
            out += c;
            backslashes = 0;
            continue;
        }
        out += QString(backslashes, QLatin1Char('\\'));
        backslashes = 0;
        out += c;
    }
    out += QString(backslashes * 2, QLatin1Char('\\'));
    out += QLatin1Char('"');
    return out;
}
#endif

} // namespace

TweakEngine::TweakEngine(QObject *parent)
    : QObject(parent)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    m_journalPath = dir + QStringLiteral("/registry-journal.jsonl");
    loadOriginals();
}

void TweakEngine::loadOriginals()
{
    QFile file(m_journalPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    while (!file.atEnd()) {
        const QJsonObject entry = QJsonDocument::fromJson(file.readLine()).object();
        // Under the tweak's current id, whatever the writing build called it: the
        // originals map is keyed by id, and currentOption() will ask for this record by
        // the name the catalogue uses now. A line left under the old spelling would be
        // the machine's original value, faithfully kept and never found again.
        const QString id =
            Migration::canonicalTweakId(entry.value(QStringLiteral("id")).toString());
        if (id.isEmpty())
            continue;

        const QString hive = entry.value(QStringLiteral("hive")).toString();
        const QString path = entry.value(QStringLiteral("path")).toString();
        const bool existed = entry.value(QStringLiteral("existed")).toBool();
        const QString type = entry.value(QStringLiteral("previousType")).toString();
        if (!trustedRecord(hive, existed, type))
            continue;

        // Every key deletion is indexed by its batch, first-or-not: canRevert() needs
        // all of them, not just the earliest.
        const QString batch = entry.value(QStringLiteral("batch")).toString();
        if (!batch.isEmpty() && isDeleteKey(entry.value(QStringLiteral("desired")).toString()))
            noteKeyDelete(batch, hive, path);

        // Only the EARLIEST entry per value matters: later ones record this app's own
        // writes, so keeping the first one preserves whatever the machine had originally.
        const QString value = entry.value(QStringLiteral("value")).toString();
        const QString key = originalKey(id, hive, path, value);
        if (m_originals.contains(key))
            continue;

        Original original;
        original.hive = hive;
        original.path = path;
        original.value = value;
        original.existed = existed;
        // Journals written before this field existed carry no opinion; assuming the key
        // was already there is the cautious reading, since it only ever prevents a delete.
        original.keyExisted = entry.value(QStringLiteral("keyExisted")).toBool(true);
        original.type = type;
        original.data = entry.value(QStringLiteral("previousData")).toString();
        original.nativeType = quint32(entry.value(QStringLiteral("previousNativeType")).toInt());
        m_originals.insert(key, original);
    }
}

void TweakEngine::noteKeyDelete(const QString &batch, const QString &hive, const QString &path)
{
    m_keyDeletes[batch].append(qMakePair(hiveKey(hive), normalisedPath(path)));
}

TweakEngine::Original TweakEngine::snapshot(const RegistryEntry &entry)
{
    Original state;
    state.hive = entry.hive;
    state.path = entry.path;
    state.value = entry.value;

    // A scheduled task: its state is the scheduler's answer, "1" or "0", which is all
    // revert() needs to put it back. The type is the pseudo-hive's own name.
    if (Tasks::isTaskEntry(entry.hive)) {
        const int on = Tasks::isEnabled(entry.path);
        state.existed = on >= 0;
        state.keyExisted = state.existed;
        state.type = Tasks::Hive;
        state.data = on == 1 ? QStringLiteral("1") : QStringLiteral("0");
        return state;
    }

    const Registry::Hive hive = Registry::hiveFromString(entry.hive);
    if (hive == Registry::Hive::Invalid)
        return state;

    const Registry::Value value = Registry::read(hive, entry.path, entry.value);
    state.existed = value.exists;
    state.type = value.type;
    state.data = value.data;
    state.nativeType = value.nativeType;
    // A value that is there proves its key is; only an absent one costs a second look.
    state.keyExisted = value.exists || Registry::keyExists(hive, entry.path);
    return state;
}

bool TweakEngine::matches(const RegistryEntry &entry, const Original &state, const QString &want)
{
    // A task is on or off; the registry sentinels mean nothing for it, and one the
    // scheduler cannot see sits at no position at all.
    if (Tasks::isTaskEntry(entry.hive)) {
        if (!state.existed || isDelete(want) || isDeleteKey(want))
            return false;
        return (state.data == QLatin1String("1")) == (want == QLatin1String("1"));
    }

    // A position expressed as a missing key is read by looking for the key, not for
    // anything inside it.
    if (isDeleteKey(want))
        return !state.keyExisted;

    // Absence is a real state: it matches only a position that asks for it.
    if (!state.existed)
        return isDelete(want);
    if (isDelete(want))
        return false;

    // Binary is compared through the canonical spelling: Windows writes the tail of a
    // startup blob as a timestamp, and the same bytes reach here upper case from one
    // source and lower case from another. Text values keep their case — for those the
    // difference is the setting.
    const bool binary = entry.type.compare(QLatin1String("BINARY"), Qt::CaseInsensitive) == 0;
    return binary ? Registry::canonicalBinary(state.data) == Registry::canonicalBinary(want)
                  : state.data == want;
}

bool TweakEngine::readsAsNonDefault(const Tweak &tweak, int index, const Original &state)
{
    for (int i = 0; i < tweak.options.size(); ++i) {
        if (i == tweak.defaultOption)
            continue;
        if (matches(tweak.reg.at(index), state, tweak.options.at(i).data.value(index)))
            return true;
    }
    return false;
}

int TweakEngine::currentOption(const Tweak &tweak) const
{
    if (tweak.reg.isEmpty() || tweak.options.isEmpty())
        return tweak.applied ? 1 : 0;   // nothing to read; take the catalogue's claim

    // Each value is read from the machine once and that snapshot is held against every
    // option. This used to re-read every value — and re-ask the Task Scheduler, over
    // COM — once per option, for every one of the seven hundred tweaks at startup; a
    // four-position service row cost four times what it needed to.
    QVector<Original> states;
    states.reserve(tweak.reg.size());
    for (const RegistryEntry &entry : tweak.reg) {
        // A hive nothing can read sits at no position at all, not at "absent".
        if (!Tasks::isTaskEntry(entry.hive)
            && Registry::hiveFromString(entry.hive) == Registry::Hive::Invalid)
            return tweak.defaultOption;
        states.append(snapshot(entry));
    }

    // Later positions win a tie: a switch whose off and on are both "value absent" would
    // otherwise never read as on, and the on state is the one the user asked about. A
    // half-written tweak — some values at one position, some at another — matches none.
    for (int i = int(tweak.options.size()) - 1; i >= 0; --i) {
        const TweakOption &option = tweak.options.at(i);
        bool all = true;
        for (int e = 0; e < tweak.reg.size() && all; ++e)
            all = matches(tweak.reg.at(e), states.at(e), option.data.value(e));
        if (all)
            return i;
    }

    return tweak.defaultOption;
}

bool TweakEngine::isApplied(const Tweak &tweak) const
{
    return currentOption(tweak) == 1;
}

QHash<QString, int> TweakEngine::readAll() const
{
    QHash<QString, int> states;
    for (const Category &category : Catalog::instance().categories())
        for (const Section &section : category.sections)
            for (const Tweak &tweak : section.tweaks)
                states.insert(tweak.id, currentOption(tweak));
    return states;
}

void TweakEngine::journal(const Tweak &tweak, int index, const RegistryEntry &entry,
                          const QString &desired, const Original &before, const QString &batch)
{
    QJsonObject record;
    record.insert(QStringLiteral("at"), QDateTime::currentDateTime().toString(Qt::ISODate));
    record.insert(QStringLiteral("id"), tweak.id);
    record.insert(QStringLiteral("index"), index);
    record.insert(QStringLiteral("name"), tweak.name);
    record.insert(QStringLiteral("hive"), entry.hive);
    record.insert(QStringLiteral("path"), entry.path);
    record.insert(QStringLiteral("value"), entry.value);
    record.insert(QStringLiteral("existed"), before.existed);
    record.insert(QStringLiteral("keyExisted"), before.keyExisted);
    record.insert(QStringLiteral("previousType"), before.type);
    record.insert(QStringLiteral("previousData"), before.data);
    // Only for a blob, where the type name may be hiding a REG_NONE or a short REG_DWORD
    // behind "BINARY". Every other line would carry a number its type already implies.
    if (before.existed && before.nativeType != 0
        && before.type.compare(QLatin1String("BINARY"), Qt::CaseInsensitive) == 0)
        record.insert(QStringLiteral("previousNativeType"), int(before.nativeType));
    record.insert(QStringLiteral("desired"), desired);
    record.insert(QStringLiteral("batch"), batch);

    QFile file(m_journalPath);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write(QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n');

    // The maps this reads back from are built once, in loadOriginals(), from the file as
    // it stood at startup — so without these lines "put it back the way this machine had
    // it" did nothing at all for any value first touched in the current session, and
    // started working only after a restart. First write wins, which is the rule
    // loadOriginals() applies to the same records. Inserted whether or not the append
    // above succeeded: a full disk should not also cost the session its knowledge of the
    // original.
    if (isDeleteKey(desired))
        noteKeyDelete(batch, entry.hive, entry.path);
    const QString key = originalKey(tweak.id, entry.hive, entry.path, entry.value);
    if (!m_originals.contains(key))
        m_originals.insert(key, before);
}

QVector<TweakEngine::Outcome> TweakEngine::apply(const QVector<QPair<const Tweak *, int>> &requests)
{
    QVector<Outcome> outcomes;
    outcomes.reserve(requests.size());

    // One id for everything this call writes. canRevert() reads it back to tell which
    // lines went in together, which is what lets it refuse to rebuild one value of a key
    // the same call deleted whole.
    const QString batch = QUuid::createUuid().toString(QUuid::WithoutBraces);

    for (const auto &request : requests) {
        const Tweak *tweak = request.first;

        Outcome outcome;
        outcome.id = tweak->id;

        // Before the clamp below, not after: qBound requires min <= max, and a tweak with
        // no options makes the max -1.
        if (tweak->reg.isEmpty() || tweak->options.isEmpty()) {
            outcome.error = Locale::tr(QStringLiteral("err.noRegDef"));
            outcomes.append(outcome);
            continue;
        }

        const int wanted = qBound(0, request.second, int(tweak->options.size()) - 1);

        // The rows for these cannot be operated, but a preset file can still name them,
        // so the refusal lives here as well as in the UI.
        if (!tweak->editable()) {
            outcome.error = Locale::tr(tweak->locked ? QStringLiteral("err.serviceLocked")
                                                     : QStringLiteral("err.notOnThisBuild"));
            outcomes.append(outcome);
            continue;
        }

        // Putting a tweak back to what Windows ships is the one direction that consults
        // the journal: the catalogue's idea of the default and what this machine actually
        // had before we touched it are not always the same value.
        const bool restoring = wanted == tweak->defaultOption && !tweak->literal;
        const TweakOption &option = tweak->options.at(wanted);

        // Elevation is decided for the whole tweak: writing half of a multi-value tweak
        // would leave the machine in a state neither side of the switch describes.
        bool needsElevation = false;
        for (const RegistryEntry &entry : tweak->reg)
            needsElevation = needsElevation
                             || Registry::requiresElevation(Registry::hiveFromString(entry.hive));

        if (needsElevation && !isElevated()) {
            outcome.elevationRequired = true;
            outcome.error = Locale::tr(QStringLiteral("err.needAdmin"));
            outcomes.append(outcome);
            continue;
        }

        // Every value this tweak owns, read before a single one of them is written.
        //
        // This used to happen inside the write loop, one entry at a time, which meant
        // entry i was recorded after entries 0…i-1 had already landed. About twenty
        // catalogue tweaks put a DELETE_KEY on their first entry and keep the rest inside
        // that same key — ctx-control is one — so the loop deleted the key and then
        // journalled "nothing was here" for values it had just destroyed. A journal that
        // says the key was empty is a journal that cannot put it back, and loadOriginals()
        // then cached that lie as what the machine originally held.
        QVector<Original> before;
        before.reserve(tweak->reg.size());
        for (const RegistryEntry &entry : tweak->reg)
            before.append(snapshot(entry));

        bool allOk = true;
        for (int i = 0; i < tweak->reg.size(); ++i) {
            const RegistryEntry &entry = tweak->reg.at(i);

            // Routed to the scheduler rather than the registry. Journalled the same way,
            // with "1"/"0" as the data, which is all revert() needs to put it back. Task
            // tweaks are literal, so the restore branch below never applies to them.
            if (Tasks::isTaskEntry(entry.hive)) {
                const QString target = option.data.value(i);
                QString error;
                if (!Tasks::setEnabled(entry.path, target == QLatin1String("1"), &error)) {
                    allOk = false;
                    if (outcome.error.isEmpty())
                        outcome.error = error;
                    continue;
                }
                journal(*tweak, i, entry, target, before.at(i), batch);
                continue;
            }

            const Registry::Hive hive = Registry::hiveFromString(entry.hive);
            if (hive == Registry::Hive::Invalid) {
                allOk = false;
                if (outcome.error.isEmpty())
                    outcome.error = Locale::tr(QStringLiteral("err.badHive"));
                continue;
            }

            QString type = entry.type;
            QString target = option.data.value(i);
            quint32 nativeType = 0;

            // Restoring writes what this machine actually had, not the catalogue's idea
            // of the Windows default — those differ whenever something else had already
            // written the value.
            if (restoring) {
                const auto original = m_originals.constFind(
                    originalKey(tweak->id, entry.hive, entry.path, entry.value));

                // …unless what it had is itself one of the tweak's other positions. A
                // machine found already sitting at "on" journals the on data as its
                // original, and writing that back as "the default" left the switch on
                // for every off that followed: found-on, off, on, off — still on. The
                // same held for the other positions of a choice and for the key-shaped
                // ctx-* tweaks. For such a machine the catalogue's default is the only
                // honest reading of "put it back".
                if (original != m_originals.cend() && !readsAsNonDefault(*tweak, i, *original)) {
                    if (original->existed) {
                        target = original->data;
                        if (!original->type.isEmpty())
                            type = original->type;
                        nativeType = original->nativeType;
                    } else {
                        // The value was not there before we wrote it. Take the key with
                        // it only when the catalogue says the key *is* the switch and the
                        // key was not there either — otherwise an unrelated setting that
                        // happens to live in the same key would go with it.
                        target = (isDeleteKey(option.data.value(i)) && !original->keyExisted)
                                     ? Registry::DeleteKeySentinel
                                     : Registry::DeleteSentinel;
                    }
                }
            }

            QString error;
            bool ok;
            if (isDeleteKey(target))
                ok = Registry::removeKey(hive, entry.path, &error);
            else if (isDelete(target))
                ok = Registry::remove(hive, entry.path, entry.value, &error);
            else
                ok = Registry::write(hive, entry.path, entry.value, type, target, &error, nativeType);
            if (!ok) {
                allOk = false;
                if (outcome.error.isEmpty())
                    outcome.error = error;
                continue;
            }

            // Journalled after the write, and only once it has landed. A line for a write
            // that never happened was a line the Log page offered to undo, and taking that
            // offer wrote the "previous" value over whatever the failed write had left
            // untouched. The record names `target` rather than the catalogue's data for
            // the same reason: it says what this write actually put there.
            journal(*tweak, i, entry, target, before.at(i), batch);
        }

        // A service's start type is two registry values the service control manager only
        // re-reads at boot. Told now, once per service, so services.msc and dependency
        // starts see the change at once. A refusal is logged rather than counted as a
        // failure: the registry write stands and takes effect at the next boot either way.
        if (allOk) {
            QSet<QString> synced;
            for (const RegistryEntry &entry : tweak->reg) {
                const QString name = serviceOf(entry.hive, entry.path, entry.value);
                if (name.isEmpty() || synced.contains(name.toLower()))
                    continue;
                synced.insert(name.toLower());
                syncService(name);
            }
        }

        outcome.ok = allOk;
        outcomes.append(outcome);
    }

    return outcomes;
}

QVector<TweakEngine::JournalEntry> TweakEngine::history(int limit) const
{
    QVector<JournalEntry> entries;

    QFile file(m_journalPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return entries;

    while (!file.atEnd()) {
        const QJsonObject record = QJsonDocument::fromJson(file.readLine()).object();
        if (record.isEmpty())
            continue;

        JournalEntry entry;
        entry.at = QDateTime::fromString(record.value(QStringLiteral("at")).toString(), Qt::ISODate);
        // The current spelling, as in loadOriginals(): the Log page looks the row up in
        // the catalogue by this id, and revert() refreshes the row's state by it.
        entry.tweakId =
            Migration::canonicalTweakId(record.value(QStringLiteral("id")).toString());
        entry.tweakName = record.value(QStringLiteral("name")).toString();
        entry.hive = record.value(QStringLiteral("hive")).toString();
        entry.path = record.value(QStringLiteral("path")).toString();
        entry.value = record.value(QStringLiteral("value")).toString();
        entry.existed = record.value(QStringLiteral("existed")).toBool();
        entry.keyExisted = record.value(QStringLiteral("keyExisted")).toBool(true);
        entry.previousType = record.value(QStringLiteral("previousType")).toString();
        entry.previousData = record.value(QStringLiteral("previousData")).toString();
        entry.previousNativeType = quint32(record.value(QStringLiteral("previousNativeType")).toInt());
        entry.desired = record.value(QStringLiteral("desired")).toString();
        entry.batch = record.value(QStringLiteral("batch")).toString();

        if (entry.tweakId.isEmpty())
            continue;

        // Left out rather than shown greyed: a line with a hive or a type the engine never
        // writes did not come from the engine, and the Log has nothing honest to say
        // about what it did.
        if (!trustedRecord(entry.hive, entry.existed, entry.previousType))
            continue;

        entries.append(entry);
    }

    // Newest first: the thing you want to undo is almost always the last thing you did.
    std::reverse(entries.begin(), entries.end());
    if (limit > 0 && entries.size() > limit)
        entries.resize(limit);
    return entries;
}

bool TweakEngine::canRevert(const JournalEntry &entry, QString *reason) const
{
    const auto refuse = [reason](const QString &key) {
        if (reason)
            *reason = Locale::tr(key);
        return false;
    };

    // A task's journal line holds the enabled flag it had; one that recorded no previous
    // state cannot be reverted.
    if (Tasks::isTaskEntry(entry.hive)) {
        if (!entry.existed)
            return refuse(QStringLiteral("task.err.notFound"));
        if (!Tasks::isTaskEntry(entry.previousType))
            return refuse(QStringLiteral("err.badType"));
    } else {
        if (Registry::hiveFromString(entry.hive) == Registry::Hive::Invalid)
            return refuse(QStringLiteral("err.badHive"));
        // Nothing is written from a line whose value was absent, so its type is not
        // asked for; a line that will be written back must name a type write() takes.
        if (entry.existed && !knownRegistryType(entry.previousType))
            return refuse(QStringLiteral("err.badType"));
    }

    // A line that recorded a whole-key deletion cannot be undone from a single value.
    // DELETE_KEY took the key and everything under it — other values, subkeys, whatever
    // else lived there — and one journal record describes one value. Writing that value
    // back would rebuild a fraction of what was removed and report it as a full undo, so
    // the honest answer is to refuse. The Log page greys these rows out for the same
    // reason; this is the guard behind that.
    if (isDeleteKey(entry.desired))
        return refuse(QStringLiteral("err.cannotRevertKeyDelete"));

    // The same refusal for the lines that went in beside it. The key-shaped ctx-* tweaks
    // delete a key on their first entry and record the values inside it on the rest, and
    // undoing one of those on its own put a context-menu verb back with nothing but its
    // icon. Every line carries the id of the apply() that wrote it; a line whose value
    // lived in — or under — a key the same batch deleted goes with the key. Lines from
    // journals written before the id existed have no siblings to check.
    if (!entry.batch.isEmpty()) {
        const QString hive = hiveKey(entry.hive);
        const QString path = normalisedPath(entry.path);
        const auto deleted = m_keyDeletes.constFind(entry.batch);
        if (deleted != m_keyDeletes.cend())
            for (const auto &key : *deleted)
                if (key.first == hive
                    && (path == key.second || path.startsWith(key.second + QLatin1Char('\\'))))
                    return refuse(QStringLiteral("err.cannotRevertInsideKeyDelete"));
    }

    return true;
}

bool TweakEngine::revert(const JournalEntry &entry, QString *error)
{
    if (!canRevert(entry, error))
        return false;

    if (Tasks::isTaskEntry(entry.hive))
        return Tasks::setEnabled(entry.path, entry.previousData == QLatin1String("1"), error);

    // Valid: canRevert() refused anything else.
    const Registry::Hive hive = Registry::hiveFromString(entry.hive);

    if (entry.existed) {
        if (!Registry::write(hive, entry.path, entry.value, entry.previousType, entry.previousData,
                             error, entry.previousNativeType))
            return false;
    } else {
        // There was no value here before, so undoing the write means taking the value
        // away.
        if (!Registry::remove(hive, entry.path, entry.value, error))
            return false;

        // …and only then, if we also made the key, dropping it — but only while it is
        // still empty. `keyExisted` is one instant's snapshot and these keys are shared:
        // thirteen catalogue tweaks write into the Windows Update policy key alone, and a
        // domain policy or another tool may have written there since. This used to be an
        // outright RegDeleteTreeW of the key, which took every one of those with it and
        // then reported success. removeEmptyKey() leaves an occupied key alone; an empty
        // policy key left behind is inert, since only DELETE_KEY positions read a key's
        // existence as state.
        if (!entry.keyExisted)
            Registry::removeEmptyKey(hive, entry.path);
    }

    // As after an apply: a start type put back in the registry is not live until the
    // service control manager hears about it.
    const QString service = serviceOf(entry.hive, entry.path, entry.value);
    if (!service.isEmpty())
        syncService(service);
    return true;
}

bool TweakEngine::isElevated()
{
    return Registry::isElevated();
}

bool TweakEngine::relaunchElevated()
{
#ifdef Q_OS_WIN
    const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());

    // The command line goes with it. This used to leave lpParameters empty, so an app
    // started with `--shell fluent --theme light` came back from the prompt as the
    // classic shell in the saved theme. argv[0] is the executable, which lpFile names.
    QStringList arguments = QCoreApplication::arguments();
    if (!arguments.isEmpty())
        arguments.removeFirst();
    QStringList quoted;
    quoted.reserve(arguments.size());
    for (const QString &argument : std::as_const(arguments))
        quoted << quoteArgument(argument);
    // Kept in a local for as long as the call needs the pointer.
    const std::wstring parameters = quoted.join(QLatin1Char(' ')).toStdWString();

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";   // this is what raises the UAC prompt
    info.lpFile = reinterpret_cast<const wchar_t *>(exe.utf16());
    info.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
    info.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&info))
        return false;   // user declined the prompt, or it failed
    if (info.hProcess)
        CloseHandle(info.hProcess);
    return true;
#else
    return false;
#endif
}
