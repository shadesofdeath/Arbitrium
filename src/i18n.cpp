#include "i18n.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSet>
#include <QSettings>

Q_LOGGING_CATEGORY(lcLocale, "tweaker.locale")

namespace Locale {

namespace {

const QVector<Language> Languages = {
    {QStringLiteral("tr"), QStringLiteral("Türkçe"), false},
    {QStringLiteral("en"), QStringLiteral("English"), false},
    {QStringLiteral("de"), QStringLiteral("Deutsch"), false},
    {QStringLiteral("fr"), QStringLiteral("Français"), false},
    {QStringLiteral("es"), QStringLiteral("Español"), false},
    {QStringLiteral("it"), QStringLiteral("Italiano"), false},
    {QStringLiteral("pt"), QStringLiteral("Português"), false},
    {QStringLiteral("pl"), QStringLiteral("Polski"), false},
    {QStringLiteral("ru"), QStringLiteral("Русский"), false},
    {QStringLiteral("ar"), QStringLiteral("العربية"), true},
};

/// Turkish: the language every key is written in first, and so the one column that is
/// complete by construction and the one every lookup falls back to.
const QString Fallback = QStringLiteral("tr");

QString g_language = Fallback;

/// Two columns of the table, not ten. The file carries every language for every key —
/// some twenty-seven thousand strings — and all of it used to sit in memory for the life
/// of the process although a lookup only ever reads two of them: the language in use and
/// Turkish behind it. So those two are what is kept. A language switch re-reads the
/// resource file for the new column, which costs one JSON parse at the moment the user
/// asks for it and nothing at any other time.
///
/// g_fallback holds a text for *every* key in the file, empty or not, which makes it the
/// list of keys as well: a key absent from it is absent from the file, and that is the
/// case tr() warns about. g_current holds only non-empty texts and only while the
/// language in use is not Turkish; a miss in it is answered from g_fallback.
QHash<QString, QString> g_fallback;
QHash<QString, QString> g_current;
bool g_loaded = false;

bool isKnown(const QString &id)
{
    for (const Language &l : Languages)
        if (l.id == id)
            return true;
    return false;
}

/// Reads the resource file and takes the column for \a language out of it, plus the
/// Turkish column when \a fallbackToo — once, at init(). A file that cannot be read
/// leaves the tables empty, which every lookup then answers with the key itself.
void load(const QString &language, bool fallbackToo)
{
    QFile file(QStringLiteral(":/data/i18n.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        qCCritical(lcLocale) << "i18n.json missing from resources";
        return;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError) {
        qCCritical(lcLocale) << "i18n.json parse error:" << err.errorString();
        return;
    }

    const QJsonObject root = doc.object();
    QHash<QString, QString> fallback;
    QHash<QString, QString> current;
    if (fallbackToo)
        fallback.reserve(root.size());
    if (language != Fallback)
        current.reserve(root.size());

    for (auto keyIt = root.constBegin(); keyIt != root.constEnd(); ++keyIt) {
        const QJsonObject entry = keyIt.value().toObject();
        if (fallbackToo)
            fallback.insert(keyIt.key(), entry.value(Fallback).toString());
        if (language != Fallback) {
            const QString text = entry.value(language).toString();
            if (!text.isEmpty())
                current.insert(keyIt.key(), text);
        }
    }

    if (fallbackToo)
        g_fallback = fallback;
    g_current = current;
}

} // namespace

const QVector<Language> &languages()
{
    return Languages;
}

void init()
{
    if (g_loaded)
        return;
    g_loaded = true;

    // The saved choice is read first so the one parse at startup can take both columns
    // in a single pass over the file.
    const QString saved = QSettings().value(QStringLiteral("appearance/language")).toString();
    if (isKnown(saved))
        g_language = saved;
    load(g_language, /*fallbackToo=*/true);
}

QString language()
{
    return g_language;
}

void setLanguage(const QString &id, Persist persist)
{
    if (!isKnown(id))
        return;
    // Persisted before the identity guard, for the reason Theme::setAppearance gives:
    // a Persist::No switch to the language already saved would otherwise be followed by
    // a settings-page pick of the same language that the guard swallows, and the one
    // call that should have written it back never does.
    if (persist == Persist::Yes)
        QSettings().setValue(QStringLiteral("appearance/language"), id);
    if (id == g_language)
        return;
    g_language = id;
    load(id, /*fallbackToo=*/false);
    Q_EMIT notifier()->languageChanged();
}

bool isRtl()
{
    for (const Language &l : Languages)
        if (l.id == g_language)
            return l.rtl;
    return false;
}

QString tr(const QString &key)
{
    const auto fallbackIt = g_fallback.constFind(key);
    if (fallbackIt == g_fallback.constEnd()) {
        // Once per key. A key missing from a paintEvent is asked for at frame rate, and
        // the same line sixty times a second buries the one that mattered — and every
        // other warning in the log with it.
        static QSet<QString> warned;
        if (!warned.contains(key)) {
            warned.insert(key);
            qCWarning(lcLocale) << "missing translation key:" << key;
        }
        return key;
    }

    const auto textIt = g_current.constFind(key);
    if (textIt != g_current.constEnd())
        return *textIt;

    // Turkish is the source language every key is written against first, so it is the
    // one fallback guaranteed to exist and to actually make sense as a sentence.
    if (!fallbackIt->isEmpty())
        return *fallbackIt;

    return key;
}

QString content(const QString &key, const QString &sourceText)
{
    // Turkish is the language catalog.json is written in, so there is nothing to look up.
    if (g_language == Fallback)
        return sourceText;

    // A key not translated yet is silent — expected during rollout — and so is one that
    // is: both are answered from g_current, which holds only the texts that exist.
    const auto textIt = g_current.constFind(key);
    if (textIt != g_current.constEnd())
        return *textIt;

    return sourceText;
}

bool isFirstRunPending()
{
    return !QSettings().value(QStringLiteral("setup/completed"), false).toBool();
}

void markSetupComplete()
{
    QSettings().setValue(QStringLiteral("setup/completed"), true);
}

Notifier *notifier()
{
    static Notifier n;
    return &n;
}

} // namespace Locale
