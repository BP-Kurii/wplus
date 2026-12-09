#pragma once

#include "editor/SpellService.h"

#include <QString>
#include <QStringList>

#include <vector>

namespace wplus {

// Where w+ finds its spelling dictionaries: <folder>/<language>/index.aff and
// index.dic in two folders, like the plugins: the user's <data>/dictionaries (downloaded ones, see
// SpellDownloads) and the program's own folder with the dictionaries that come with w+ (German
// and English). The user's copy of a language wins. The user's own words are in
// <data>/dictionaries/user.txt (one word per line, UTF-8).
namespace SpellDictionaries {

// The user's folder.
QString folder(const QString &dataDirectory);
// The program's folder: <program>/dictionaries, on Linux after installation
// <program>/../share/wplus/dictionaries. The environment variable WPLUS_DICTIONARY_DIR replaces
// it ("none": no program folder; the tests set that, see TestUtil.h).
QString bundledFolder();
// The languages with both files in either folder, sorted ("cs", "de", "en", "en-GB" ...).
QStringList installed(const QString &dataDirectory);
// The folder that holds `id` (the user's first), or empty.
QString folderOf(const QString &dataDirectory, const QString &id);
// True if `id` is in the user's folder (it can be removed there).
bool isUsers(const QString &dataDirectory, const QString &id);
// The languages to check with: the chosen ones that are installed; none chosen: the system's
// language and English, if installed.
std::vector<SpellLanguage> languagesFor(const QString &dataDirectory, const QStringList &chosen);
// The language a dictionary id stands for, in the UI language ("Deutsch", "English (UK)").
QString displayName(const QString &id);

QStringList userWords(const QString &dataDirectory);
bool addUserWord(const QString &dataDirectory, const QString &word);
bool setUserWords(const QString &dataDirectory, const QStringList &words);

} // namespace SpellDictionaries

} // namespace wplus
