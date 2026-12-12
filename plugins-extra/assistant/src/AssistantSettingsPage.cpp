#include "AssistantSettingsPage.h"

#include "ChatSession.h"
#include "Tools.h"

#include <QCoreApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

namespace assistant {

namespace {

QString kindName(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::Anthropic:
        return QStringLiteral("Anthropic (Claude)");
    case ProviderKind::OpenAI:
        return QStringLiteral("OpenAI (ChatGPT)");
    case ProviderKind::Gemini:
        return QStringLiteral("Google (Gemini)");
    case ProviderKind::Ollama:
        return QStringLiteral("Ollama");
    case ProviderKind::ClaudeCode:
        return QCoreApplication::translate("assistant::AssistantSettingsPage", "Claude Code (subscription)");
    case ProviderKind::OpenAICompatible:
        break;
    }
    return QCoreApplication::translate("assistant::AssistantSettingsPage", "OpenAI-compatible");
}

} // namespace

AssistantSettingsPage::AssistantSettingsPage(wplus::PluginHost &host, std::function<void()> applied, QWidget *parent)
    : QObject(parent)
    , m_host(host)
    , m_applied(std::move(applied))
    , m_settings(AssistantSettings::load(host))
    , m_session(new ChatSession(this))
{
    m_widget = new QWidget(parent);
    auto *layout = new QVBoxLayout(m_widget);

    auto *providers = new QGroupBox(tr("Models"));
    auto *providersLayout = new QHBoxLayout(providers);
    auto *left = new QVBoxLayout;
    m_list = new QListWidget;
    m_list->setObjectName(QStringLiteral("assistantProviders"));
    m_list->setMaximumWidth(170);
    left->addWidget(m_list);
    auto *add = new QPushButton(tr("Add Server..."));
    add->setToolTip(tr("An OpenAI-compatible server: LM Studio, llama.cpp, vLLM, OpenRouter, a company proxy"));
    m_remove = new QPushButton(tr("Remove"));
    left->addWidget(add);
    left->addWidget(m_remove);
    providersLayout->addLayout(left);

    auto *form = new QFormLayout;
    m_name = new QLineEdit;
    m_kind = new QLabel;
    m_url = new QLineEdit;
    m_key = new QLineEdit;
    m_key->setObjectName(QStringLiteral("assistantKey"));
    m_key->setEchoMode(QLineEdit::Password);
    m_deleteKey = new QPushButton(tr("Delete Key"));
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_key, 1);
    keyRow->addWidget(m_deleteKey);
    m_models = new QPlainTextEdit;
    m_models->setObjectName(QStringLiteral("assistantModels"));
    m_models->setPlaceholderText(tr("One model per line, the first is the default"));
    m_models->setMaximumHeight(m_widget->fontMetrics().lineSpacing() * 7);
    m_fetch = new QPushButton(tr("Fetch Models"));
    m_fetchState = new QLabel;
    m_fetchState->setWordWrap(true);
    auto *fetchRow = new QHBoxLayout;
    fetchRow->addWidget(m_fetch);
    fetchRow->addWidget(m_fetchState, 1);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Type:"), m_kind);
    form->addRow(tr("Address:"), m_url);
    form->addRow(tr("API key:"), keyRow);
    form->addRow(tr("Models:"), m_models);
    form->addRow(QString(), fetchRow);
    auto *note = new QLabel(tr("The key is kept in w+'s secret store (the system keychain or the encrypted vault, "
                               "see Preferences > API), never in a file. Check a provider in the list to use it."));
    note->setWordWrap(true);
    form->addRow(note);
    providersLayout->addLayout(form, 1);
    layout->addWidget(providers);

    auto *general = new QGroupBox(tr("Instructions"));
    auto *generalForm = new QFormLayout(general);
    m_system = new QPlainTextEdit(m_settings.systemAddition);
    m_system->setObjectName(QStringLiteral("assistantSystem"));
    m_system->setPlaceholderText(tr("Added to every chat, e.g. \"I work with Symfony 7 and PHP 8.3.\""));
    m_system->setMaximumHeight(m_widget->fontMetrics().lineSpacing() * 5);
    generalForm->addRow(tr("Your instructions:"), m_system);
    m_contextFiles = new QCheckBox(tr("Send the project's instruction files along (from the document's folder and above)"));
    m_contextFiles->setChecked(m_settings.contextFiles);
    generalForm->addRow(m_contextFiles);
    m_contextNames = new QLineEdit(m_settings.contextNames.join(QStringLiteral(", ")));
    generalForm->addRow(tr("Files:"), m_contextNames);
    m_maxTokens = new QSpinBox;
    m_maxTokens->setRange(1024, 128000);
    m_maxTokens->setSingleStep(4096);
    m_maxTokens->setValue(m_settings.maxTokens);
    m_maxTokens->setToolTip(tr("The longest answer (Claude); longer ones are cut off"));
    generalForm->addRow(tr("Longest answer (tokens):"), m_maxTokens);
    m_autoCompare = new QCheckBox(tr("Show a revised version of the text as a comparison right away"));
    m_autoCompare->setToolTip(tr("When the answer's code is mostly the selection or document sent along (e.g. \"comment the "
                                 "variables\"): your document on the left, the answer on the right, to take over piece by piece"));
    m_autoCompare->setChecked(m_settings.autoCompare);
    generalForm->addRow(m_autoCompare);
    layout->addWidget(general);

    auto *secrets = new QGroupBox(tr("Secrets"));
    auto *secretsForm = new QFormLayout(secrets);
    m_maskSecrets = new QCheckBox(tr("Replace passwords, keys and tokens by placeholders before sending"));
    m_maskSecrets->setObjectName(QStringLiteral("assistantMaskSecrets"));
    m_maskSecrets->setToolTip(tr("In the question, the text sent along, the instruction files and the tools' results; "
                                 "the answers and proposals get the real values back. The values stay in memory only, "
                                 "for one chat. Claude Code then reads files only through w+'s tools (it still reads "
                                 "CLAUDE.md itself). The detection is a guess: it finds common names and formats, not every secret."));
    m_maskSecrets->setChecked(m_settings.maskSecrets);
    secretsForm->addRow(m_maskSecrets);
    m_secretPatterns = new QPlainTextEdit(m_settings.secretPatterns.join(QLatin1Char('\n')));
    m_secretPatterns->setObjectName(QStringLiteral("assistantSecretPatterns"));
    m_secretPatterns->setPlaceholderText(tr("Your own patterns, one regular expression per line; with a group, only the group "
                                            "is replaced, e.g. customer_id=(\\d+)"));
    m_secretPatterns->setMaximumHeight(m_widget->fontMetrics().lineSpacing() * 4);
    secretsForm->addRow(tr("Patterns:"), m_secretPatterns);
    connect(m_maskSecrets, &QCheckBox::toggled, m_secretPatterns, &QWidget::setEnabled);
    m_secretPatterns->setEnabled(m_settings.maskSecrets);
    m_gitProtect = new QCheckBox(tr("Do not run git in repositories whose own configuration starts programs"));
    m_gitProtect->setObjectName(QStringLiteral("assistantGitProtect"));
    m_gitProtect->setToolTip(tr("A repository from a download or an archive can name programs in its .git/config (filters, "
                                "textconv, gpg) that git starts when the model reads the repository's history."));
    m_gitProtect->setChecked(m_settings.gitProtect);
    secretsForm->addRow(m_gitProtect);
    layout->addWidget(secrets);

    // w+'s command line for Claude Code.
    auto *cli = new QGroupBox(tr("Claude Code"));
    auto *cliForm = new QFormLayout(cli);
    m_cliTools = new QComboBox;
    m_cliTools->setObjectName(QStringLiteral("assistantCliTools"));
    m_cliTools->addItem(tr("None"), cliToolsName(CliTools::Off));
    m_cliTools->addItem(tr("A selection: reading, finding, pointing"), cliToolsName(CliTools::Selection));
    m_cliTools->addItem(tr("All commands"), cliToolsName(CliTools::All));
    m_cliTools->setCurrentIndex(std::max(0, m_cliTools->findData(cliToolsName(m_settings.cliTools))));
    cliForm->addRow(tr("w+'s command line tools:"), m_cliTools);
    auto *cliNote = new QLabel(tr("Besides the assistant's own tools, Claude Code gets w+'s command line (\"wplus mcp\"): the "
                                  "selection reads outlines, JSONPath/XPath, error lists, search results, comparisons and binary "
                                  "files (reverse engineering), points at places and waits; with all commands it can also change "
                                  "documents and settings at once, without a proposal. Needs Preferences > General > Command line; "
                                  "secrets are masked there by its own setting."));
    cliNote->setWordWrap(true);
    cliForm->addRow(cliNote);
    layout->addWidget(cli);

    // The user's tools: JSON files, read when a chat starts (UserTools.h).
    auto *tools = new QGroupBox(tr("Your tools"));
    auto *toolsLayout = new QVBoxLayout(tools);
    const QString toolFolder = m_host.dataDirectory() + QStringLiteral("/tools");
    QStringList problems;
    const std::vector<UserTool> found = loadUserTools(toolFolder, ToolBox::builtInNames(), &problems);
    QStringList names;
    for (const UserTool &tool : found)
        names << tool.name;
    auto *toolsNote = new QLabel(
        tr("HTTP requests (also through the API menu, with its environment) and w+ commands the model may use, one JSON file "
           "each in %1 (see the plugin's README). Requests other than GET and every command are only run after you agreed.")
            .arg(QDir::toNativeSeparators(toolFolder)));
    toolsNote->setWordWrap(true);
    toolsNote->setTextInteractionFlags(Qt::TextSelectableByMouse);
    toolsLayout->addWidget(toolsNote);
    auto *toolsFound = new QLabel(names.isEmpty() ? tr("None yet.") : tr("Found: %1").arg(names.join(QStringLiteral(", "))));
    toolsFound->setObjectName(QStringLiteral("assistantUserTools"));
    toolsFound->setWordWrap(true);
    toolsLayout->addWidget(toolsFound);
    if (!problems.isEmpty()) {
        auto *toolsProblems = new QLabel(problems.join(QLatin1Char('\n')));
        toolsProblems->setWordWrap(true);
        toolsProblems->setStyleSheet(QStringLiteral("color: #c0392b"));
        toolsLayout->addWidget(toolsProblems);
    }
    auto *openTools = new QPushButton(tr("Open Folder"));
    connect(openTools, &QPushButton::clicked, this, [toolFolder] {
        QDir().mkpath(toolFolder);
        QDesktopServices::openUrl(QUrl::fromLocalFile(toolFolder));
    });
    auto *toolsRow = new QHBoxLayout;
    toolsRow->addWidget(openTools);
    toolsRow->addStretch(1);
    toolsLayout->addLayout(toolsRow);
    layout->addWidget(tools);
    layout->addStretch(1);

    for (const Provider &provider : m_settings.providers) {
        auto *item = new QListWidgetItem(provider.name, m_list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(provider.enabled ? Qt::Checked : Qt::Unchecked);
    }
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        keepProvider();
        showProvider(row);
    });
    connect(m_contextFiles, &QCheckBox::toggled, m_contextNames, &QWidget::setEnabled);
    m_contextNames->setEnabled(m_settings.contextFiles);
    connect(add, &QPushButton::clicked, this, &AssistantSettingsPage::addProvider);
    connect(m_remove, &QPushButton::clicked, this, &AssistantSettingsPage::removeProvider);
    connect(m_fetch, &QPushButton::clicked, this, &AssistantSettingsPage::fetchModels);
    connect(m_deleteKey, &QPushButton::clicked, this, [this] {
        if (m_row < 0)
            return;
        const QString id = m_settings.providers[size_t(m_row)].id;
        m_newKeys.remove(id);
        m_removedKeys.insert(id);
        m_key->clear();
        m_key->setPlaceholderText(tr("deleted when you click OK"));
    });
    m_list->setCurrentRow(0);
}

void AssistantSettingsPage::showProvider(int row)
{
    m_row = row;
    const bool valid = row >= 0 && row < int(m_settings.providers.size());
    for (QWidget *w : std::initializer_list<QWidget *>{m_name, m_url, m_key, m_deleteKey, m_models, m_fetch})
        w->setEnabled(valid);
    if (!valid)
        return;
    const Provider &provider = m_settings.providers[size_t(row)];
    m_name->setText(provider.name);
    m_kind->setText(kindName(provider.kind));
    m_url->setText(provider.baseUrl);
    const bool program = provider.kind == ProviderKind::ClaudeCode;
    m_url->setPlaceholderText(program ? tr("empty: \"claude\" on the PATH (%1)").arg(ClaudeCode::program(Provider{}).isEmpty()
                                                                                       ? tr("not found")
                                                                                       : ClaudeCode::program(Provider{}))
                                      : QString());
    m_url->setToolTip(program ? tr("The path of the claude program; signed in with your Claude subscription (claude /login)")
                              : tr("The address of the server"));
    m_key->setText(m_newKeys.value(provider.id));
    const bool noKey = provider.kind == ProviderKind::Ollama || program;
    m_key->setPlaceholderText(noKey ? tr("not needed")
                              : m_removedKeys.contains(provider.id) ? tr("deleted when you click OK")
                                                                    : tr("unchanged (type a new one to replace it)"));
    m_key->setEnabled(!noKey);
    m_deleteKey->setEnabled(!noKey);
    m_models->setPlainText(provider.models.join(QLatin1Char('\n')));
    m_remove->setEnabled(!provider.isBuiltIn());
    m_fetchState->clear();
}

void AssistantSettingsPage::keepProvider()
{
    if (m_row < 0 || m_row >= int(m_settings.providers.size()))
        return;
    Provider &provider = m_settings.providers[size_t(m_row)];
    provider.name = m_name->text().trimmed().isEmpty() ? provider.name : m_name->text().trimmed();
    provider.baseUrl = m_url->text().trimmed();
    QStringList models;
    for (const QString &line : m_models->toPlainText().split(QLatin1Char('\n')))
        if (!line.trimmed().isEmpty())
            models << line.trimmed();
    models.removeDuplicates();
    provider.models = models;
    if (!m_key->text().isEmpty()) {
        m_newKeys.insert(provider.id, m_key->text());
        m_removedKeys.remove(provider.id);
    }
    if (QListWidgetItem *item = m_list->item(m_row))
        item->setText(provider.name);
}

QString AssistantSettingsPage::keyFor(const Provider &provider)
{
    if (m_newKeys.contains(provider.id))
        return m_newKeys.value(provider.id);
    if (m_removedKeys.contains(provider.id))
        return {};
    return m_host.secret(QStringLiteral("key/") + provider.id).value_or(QString());
}

void AssistantSettingsPage::fetchModels()
{
    keepProvider();
    if (m_row < 0)
        return;
    const Provider provider = m_settings.providers[size_t(m_row)];
    if (provider.kind == ProviderKind::ClaudeCode) {
        // Its aliases always mean the newest model; full names ("claude-opus-5-5") work too.
        QStringList merged = provider.models;
        for (const QString &model : ClaudeCode::models())
            if (!merged.contains(model))
                merged << model;
        m_settings.providers[size_t(m_row)].models = merged;
        m_models->setPlainText(merged.join(QLatin1Char('\n')));
        m_fetchState->setText(tr("Claude Code's names: they always mean the newest model"));
        return;
    }
    if (m_host.isOffline() && !provider.isLocal()) {
        m_fetchState->setText(tr("w+ is offline"));
        return;
    }
    const QString key = provider.needsKey() || provider.kind == ProviderKind::OpenAICompatible ? keyFor(provider) : QString();
    if (provider.needsKey() && key.isEmpty()) {
        m_fetchState->setText(tr("Type the API key first"));
        return;
    }
    m_fetch->setEnabled(false);
    m_fetchState->setText(tr("Fetching..."));
    const QString id = provider.id;
    m_session->fetchModels(provider, key, [this, id](const QStringList &models, const QString &error) {
        m_fetch->setEnabled(true);
        Provider *target = m_settings.findProvider(id);
        if (!target)
            return;
        if (models.isEmpty()) {
            m_fetchState->setText(tr("Failed: %1").arg(error));
            return;
        }
        // Models already listed keep their place (the first is the default).
        QStringList merged = target->models;
        for (const QString &model : models)
            if (!merged.contains(model))
                merged << model;
        target->models = merged;
        m_fetchState->setText(tr("%n model(s)", nullptr, int(models.size())));
        if (m_row >= 0 && m_settings.providers[size_t(m_row)].id == id)
            m_models->setPlainText(merged.join(QLatin1Char('\n')));
    });
}

void AssistantSettingsPage::addProvider()
{
    keepProvider();
    bool ok = false;
    const QString url = QInputDialog::getText(m_widget, tr("Add Server"),
                                              tr("Address of the OpenAI-compatible server (LM Studio: http://localhost:1234):"),
                                              QLineEdit::Normal, QStringLiteral("http://localhost:1234"), &ok);
    if (!ok || url.trimmed().isEmpty())
        return;
    int n = 1;
    while (m_settings.findProvider(QStringLiteral("custom-%1").arg(n)))
        ++n;
    Provider provider;
    provider.id = QStringLiteral("custom-%1").arg(n);
    provider.kind = ProviderKind::OpenAICompatible;
    provider.name = tr("Server %1").arg(n);
    provider.baseUrl = url.trimmed();
    m_settings.providers.push_back(provider);
    auto *item = new QListWidgetItem(provider.name, m_list);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Checked);
    m_row = -1; // the form belongs to no provider until the new one is shown
    m_list->setCurrentRow(m_list->count() - 1);
}

void AssistantSettingsPage::removeProvider()
{
    if (m_row < 0 || m_settings.providers[size_t(m_row)].isBuiltIn())
        return;
    const int row = m_row;
    m_removedKeys.insert(m_settings.providers[size_t(row)].id);
    m_newKeys.remove(m_settings.providers[size_t(row)].id);
    m_settings.providers.erase(m_settings.providers.begin() + row);
    m_row = -1;
    delete m_list->takeItem(row);
    showProvider(m_list->currentRow());
}

void AssistantSettingsPage::apply()
{
    keepProvider();
    for (int i = 0; i < m_list->count() && i < int(m_settings.providers.size()); ++i)
        m_settings.providers[size_t(i)].enabled = m_list->item(i)->checkState() == Qt::Checked;
    // A key just typed means: use it.
    for (Provider &provider : m_settings.providers)
        if (m_newKeys.contains(provider.id))
            provider.enabled = true;
    m_settings.systemAddition = m_system->toPlainText();
    m_settings.contextFiles = m_contextFiles->isChecked();
    QStringList names;
    for (const QString &name : m_contextNames->text().split(QLatin1Char(',')))
        if (!name.trimmed().isEmpty())
            names << name.trimmed();
    m_settings.contextNames = names.isEmpty() ? AssistantSettings::ContextNamesDefault() : names;
    m_settings.maxTokens = m_maxTokens->value();
    m_settings.autoCompare = m_autoCompare->isChecked();
    m_settings.maskSecrets = m_maskSecrets->isChecked();
    m_settings.gitProtect = m_gitProtect->isChecked();
    m_settings.cliTools = cliToolsFrom(m_cliTools->currentData().toString());
    QStringList patterns;
    for (const QString &line : m_secretPatterns->toPlainText().split(QLatin1Char('\n')))
        if (!line.trimmed().isEmpty())
            patterns << line.trimmed();
    m_settings.secretPatterns = patterns;
    // The current choice may be gone; the panel's own choice stays otherwise.
    const AssistantSettings stored = AssistantSettings::load(m_host);
    m_settings.provider = stored.provider;
    m_settings.model = stored.model;
    m_settings.effort = stored.effort;
    m_settings.attach = stored.attach;
    m_settings.save(m_host);
    for (auto it = m_newKeys.cbegin(); it != m_newKeys.cend(); ++it)
        if (!m_host.setSecret(QStringLiteral("key/") + it.key(), it.value()))
            m_host.showStatusMessage(tr("The API key for %1 could not be stored").arg(it.key()), 8000);
    for (const QString &id : std::as_const(m_removedKeys))
        m_host.setSecret(QStringLiteral("key/") + id, QString());
    m_newKeys.clear();
    m_removedKeys.clear();
    if (m_applied)
        m_applied();
}

} // namespace assistant
