#pragma once

#include <QString>

#include <memory>
#include <utility>
#include <vector>

class QTranslator;

namespace wplus {

// UI languages w+ ships translations for, plus the user's own (wplus_<code>.ts or .qm in the
// user's translation folder), as (code, native name), e.g. ("de", "Deutsch").
// English is the source language and needs no translation file.
std::vector<std::pair<QString, QString>> availableLanguages();

// "<data>/translations": the user's own translations. Set once by main() before
// installTranslations(); empty (the default) means none.
void setUserTranslationFolder(const QString &folder);
QString userTranslationFolder();

// Whether `code` looks like a language code ("de", "pt_BR", "zh-Hans"): settings keep any such
// code, its translation file may come later.
bool isLanguageCode(const QString &code);

// The language to use: `setting` if not empty, otherwise the best match for the system's UI languages.
QString resolveLanguage(const QString &setting);

// The language of `available` for one of the system's UI languages ("de-AT", "zh-Hant-HK"):
// the same code with its region ("zh_TW"), Chinese by script or region (Traditional for Hant,
// TW, HK, MO, else Simplified), else the bare code ("de"). Empty if none fits.
QString matchUiLanguage(const QString &uiLanguage, const QStringList &available);

// The user's own translation `<base>_<language>` from the user's folder: a .qm, or a .ts read as
// it is (no lrelease needed). nullptr if there is none.
std::unique_ptr<QTranslator> loadUserTranslation(const QString &base, const QString &language);

// A .ts file as a translator (the user's own translations). Exposed for tests.
std::unique_ptr<QTranslator> loadTsTranslation(const QString &file, const QString &language);

// Which plural form (0, 1, 2) of a %n text a language uses for `n`, as Qt's lrelease does for
// the shipped languages (one form: Japanese, Chinese, Korean...; three: Polish, Russian...).
int pluralForm(const QString &language, int n);

// Installs the translators for w+ and for Qt's own dialogs (buttons, file dialog).
// Call once at startup, before any window is created. Returns the language that is used.
QString installTranslations(const QString &setting);

// The UI language in use ("en" until installTranslations() chose another one); plugins'
// translations follow it. setCurrentLanguage() is for tests.
QString currentLanguage();
void setCurrentLanguage(const QString &language);

} // namespace wplus
