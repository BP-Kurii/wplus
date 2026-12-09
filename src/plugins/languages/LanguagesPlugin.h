#pragma once

#include "DescribedLanguage.h"

#include <QObject>

namespace wplus::languages {

// Programming and script languages: the built-in descriptions (Batch,
// PowerShell, Shell, NSIS, PHP, JavaScript, CSS, C#, C/C++, Go, ...) and the user's own in
// <data>/languages, read at run time; a user's description with the same id replaces the
// built-in one. It is the language engine of other plugins too: their language
// packs and the languages they make from descriptions of their own.
class LanguagesPlugin : public QObject, public Plugin, public LanguageEngine
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.languages"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    // Preferences > Plugins > Programming Languages: which languages are used.
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;
    void *extension(QByteArrayView name) override
    {
        return name == QByteArrayView(kLanguageEngineExtension) ? static_cast<LanguageEngine *>(this) : nullptr;
    }
    // LanguageEngine (1.39).
    std::unique_ptr<FormatPlugin> createLanguage(const QByteArray &description, const QStringList &folders, QString *error) override;
    void setLanguagePacks(const QStringList &folders) override;
    // Languages switched off by their id (kept in the settings); registers the others again.
    void setDisabled(const QStringList &ids);
    QStringList disabled() const { return m_disabled; }
    // The languages in use (registered as formats).
    std::vector<const DescribedLanguage *> activeLanguages() const;

    QString userFolder() const; // <data>/languages (the host's data folder)
    // The built-in descriptions, then those of language packs (folders or ":/" paths of other
    // plugins), then the user's in `folder` (empty: none); a later one with the same id
    // replaces an earlier one. Built-in and packs are read on first use, the user's completely.
    static std::vector<std::unique_ptr<DescribedLanguage>> loadDescriptions(const QString &folder, QStringList *errors = nullptr,
                                                                            const QStringList &packs = {});

private:
    void reload();

    void registerLanguages(bool add);
    // Mistakes found when the rest of a description is read: in the status bar.
    void reportLoadErrors(DescribedLanguage &language, const QString &name);

    PluginHost *m_host = nullptr;
    std::vector<std::unique_ptr<DescribedLanguage>> m_languages; // all, also those switched off
    QStringList m_disabled;
    QStringList m_packs; // the folders of the language packs, from w+
    bool m_active = false;
};

} // namespace wplus::languages
