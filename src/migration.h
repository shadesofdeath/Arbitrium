// migration.h — cleanup for keys an older build of this app left behind.
//
// When a tweak's registry shape changes, the entries the previous version wrote stop
// being reachable: the new definition no longer names them, so reverting the tweak
// cannot take them back out. Anything stranded that way is removed here, once, at
// startup.
//
// The rule this stays inside: only keys and values Arbitrium itself created are touched,
// recognised by the name it gave them. Nothing that belongs to Windows or to another
// program is in reach of this file.
//
// The other thing an older build leaves behind is its *names*: a preset, the journal and
// the pending stash all refer to a tweak by its catalogue id, and an id that has since
// been respelt would make every one of those files point at nothing. canonicalTweakId()
// is the bridge — old spelling in, current spelling out — and it maps on the way in
// rather than rewriting the files, so a file stays readable by the build that wrote it.

#pragma once

#include <QString>

class Migration
{
public:
    /// Runs whatever steps this install has not seen yet and records how far it got.
    /// Steps that fail are simply skipped — none of them is worth blocking startup for.
    static void runOnce();

    /// The id a tweak goes by in this build, for an id read from anywhere outside the
    /// running catalogue: a preset file, the QSettings stash, a journal line. Renamed ids
    /// are listed under `renamed` in catalog.json, old spelling to new; an id not listed
    /// there comes back exactly as it went in, so this is safe to put in front of every
    /// such read whether or not the id is a current one.
    static QString canonicalTweakId(const QString &id);
};
