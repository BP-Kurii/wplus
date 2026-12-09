#include "LanguagesPlugin.h"
#include "../SimpleSettingsPage.h"

#include <QAction>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QUrl>

#include <map>

namespace wplus::languages {

namespace {

// Where a language finds its function reference and the programs scripts call
//: in commands/ and programs/ of each folder, the first folder first.
void useFolders(DescribedLanguage &language, const QStringList &folders)
{
    QStringList references;
    QStringList programs;
    for (const QString &folder : folders) {
        references << QDir(folder).filePath(QStringLiteral("commands/%1.json").arg(language.formatId()));
        programs << QDir(folder).filePath(QStringLiteral("programs"));
    }
    language.setReferencePaths(references);
    language.setProgramPaths(programs);
}

} // namespace

QString LanguagesPlugin::name() const
{
    return tr("Programming Languages");
}

QString LanguagesPlugin::description() const
{
    return tr("Colors, folding and suggestions for Batch, PowerShell, Shell, NSIS, PHP, JavaScript, CSS, C#, C/C++, Go and "
              "more; further languages can be described in JSON files.");
}

QString LanguagesPlugin::userFolder() const
{
    return m_host ? m_host->dataDirectory() + QStringLiteral("/languages") : QString();
}

std::vector<std::unique_ptr<DescribedLanguage>> LanguagesPlugin::loadDescriptions(const QString &folder, QStringList *errors,
                                                                                  const QStringList &packs)
{
    std::map<QString, std::unique_ptr<DescribedLanguage>> byId; // later files replace earlier ones with the same id
    // Built-in and packs: only what finding a language needs; the rest when a file of it is
    // opened. The user's own completely, so mistakes in them show at once.
    const auto load = [&](const QString &directory, DescribedLanguage::Loading loading) {
        const QDir dir(directory);
        for (const QString &fileName : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
            QFile file(dir.filePath(fileName));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            QString error;
            auto language = DescribedLanguage::fromJson(file.readAll(), &error, loading);
            if (!language) {
                if (errors)
                    *errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(file.fileName()), error);
                continue;
            }
            language->setSource(file.fileName());
            byId[language->formatId()] = std::move(language);
        }
    };
    load(QStringLiteral(":/languages"), DescribedLanguage::Loading::OnFirstUse);
    for (const QString &pack : packs)
        load(pack, DescribedLanguage::Loading::OnFirstUse);
    if (!folder.isEmpty())
        load(folder, DescribedLanguage::Loading::Full);
    // The command references and the programs scripts call: the user's own
    // first, then the packs' (the last pack first), then the built-in ones.
    QStringList folders;
    if (!folder.isEmpty())
        folders << folder;
    for (auto it = packs.rbegin(); it != packs.rend(); ++it)
        folders << *it;
    folders << QStringLiteral(":/languages");
    std::vector<std::unique_ptr<DescribedLanguage>> languages;
    for (auto &[id, language] : byId) {
        useFolders(*language, folders);
        languages.push_back(std::move(language));
    }
    return languages;
}

std::unique_ptr<FormatPlugin> LanguagesPlugin::createLanguage(const QByteArray &description, const QStringList &folders, QString *error)
{
    auto language = DescribedLanguage::fromJson(description, error, DescribedLanguage::Loading::OnFirstUse);
    if (!language)
        return nullptr;
    useFolders(*language, folders);
    reportLoadErrors(*language, language->formatId());
    return language;
}

void LanguagesPlugin::setLanguagePacks(const QStringList &folders)
{
    if (folders == m_packs)
        return;
    m_packs = folders;
    if (m_host && m_active)
        reload();
}

void LanguagesPlugin::reportLoadErrors(DescribedLanguage &language, const QString &name)
{
    // Called on the thread that first used the language; shown in the status bar.
    language.setLoadErrorHandler([this, name](const QString &error) {
        QMetaObject::invokeMethod(this, [this, text = QStringLiteral("%1: %2").arg(name, error)] {
            if (m_host)
                m_host->beginProgress(tr("Language descriptions"))->fail(tr("Some language descriptions could not be read:\n%1").arg(text));
        }, Qt::QueuedConnection);
    });
}

void LanguagesPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    m_disabled = host.value(QStringLiteral("disabled")).toStringList();
    m_active = true;
    reload();
    const QStringList menu{tr("Programming Languages")};
    connect(host.addMenuAction(menu, tr("&Reload Language Descriptions"), QStringLiteral("reload")), &QAction::triggered, this, &LanguagesPlugin::reload);
    connect(host.addMenuAction(menu, tr("Open the &Folder of Language Descriptions"), QStringLiteral("openFolder")), &QAction::triggered, this, [this] {
        QDir().mkpath(userFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(userFolder()));
    });
}

void LanguagesPlugin::reload()
{
    if (!m_host)
        return;
    registerLanguages(false);
    QStringList errors;
    m_languages = loadDescriptions(userFolder(), &errors, m_packs);
    // Mistakes in the rest of a description read on first use (a pack's) show when it is used.
    for (const auto &language : m_languages)
        reportLoadErrors(*language, QDir::toNativeSeparators(language->source()));
    registerLanguages(true);
    if (!errors.isEmpty()) {
        ProgressReporter *report = m_host->beginProgress(tr("Language descriptions"));
        report->fail(tr("Some language descriptions could not be read:\n%1").arg(errors.join(QLatin1Char('\n'))));
    }
}

void LanguagesPlugin::shutdown()
{
    m_active = false;
    if (!m_host)
        return;
    registerLanguages(false);
}

void LanguagesPlugin::registerLanguages(bool add)
{
    for (const auto &language : m_languages) {
        if (!add)
            m_host->removeFormat(language.get()); // also those switched off: removing twice does nothing
        else if (!m_disabled.contains(language->formatId()))
            m_host->addFormat(language.get());
    }
}

std::vector<const DescribedLanguage *> LanguagesPlugin::activeLanguages() const
{
    std::vector<const DescribedLanguage *> out;
    for (const auto &language : m_languages)
        if (!m_disabled.contains(language->formatId()))
            out.push_back(language.get());
    return out;
}

void LanguagesPlugin::setDisabled(const QStringList &ids)
{
    QStringList sorted = ids;
    sorted.sort();
    if (sorted == m_disabled)
        return;
    if (m_host)
        registerLanguages(false);
    m_disabled = sorted;
    if (m_host) {
        m_host->setValue(QStringLiteral("disabled"), m_disabled);
        registerLanguages(true);
    }
}

PluginSettingsPage *LanguagesPlugin::createSettingsPage(QWidget *parent)
{
    std::vector<ListedEntry> entries;
    for (const auto &language : m_languages) {
        const bool own = !language->source().startsWith(QLatin1Char(':'));
        QString detail = language->extensions().join(QStringLiteral(", "));
        if (own)
            detail += (detail.isEmpty() ? QString() : QStringLiteral("  ·  ")) + tr("own description: %1").arg(QDir::toNativeSeparators(language->source()));
        entries.push_back({language->formatId(), language->formatName(), detail});
    }
    std::sort(entries.begin(), entries.end(), [](const ListedEntry &a, const ListedEntry &b) {
        return QString::localeAwareCompare(a.name, b.name) < 0;
    });
    return makeEntryListPage(parent,
                             tr("Languages switched off are not recognized: their files open as plain text. Your own "
                                "descriptions (JSON files) in the folder below add languages or replace built-in ones."),
                             entries, QSet<QString>(m_disabled.begin(), m_disabled.end()), tr("Open the Folder of Own Descriptions"),
                             [this] {
                                 QDir().mkpath(userFolder());
                                 QDesktopServices::openUrl(QUrl::fromLocalFile(userFolder()));
                             },
                             [this](const QStringList &off) { setDisabled(off); });
}

} // namespace wplus::languages
