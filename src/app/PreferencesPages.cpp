// The built-in pages of the preferences dialog.
#include "UiColors.h"

#include "PreferencesDialog.h"
#include "SettingsProfilesPage.h"
#include "ApiSecrets.h"
#include "Translations.h"
#include "FileAssociationsUi.h"
#include "ShortcutMap.h"
#include "SpellDictionaries.h"
#include "SchemaLibrary.h"
#include "SpellDownloads.h"
#include "Themes.h"
#include "MainWindow.h"
#include "editor/FormatRegistry.h"

#include "core/Notes.h"
#include "core/ProjectRoot.h"
#include "core/SearchPattern.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include "editor/ColorPicker.h"
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QListWidget>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStyleHints>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

QCheckBox *checkBox(const QString &objectName, const QString &text, QWidget *parent)
{
    auto *box = new QCheckBox(text, parent);
    box->setObjectName(objectName);
    return box;
}

QLabel *note(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    makeNote(label);
    return label;
}

// A category whose settings come with later features.
class PlaceholderPage : public PreferencesPage
{
    Q_OBJECT

public:
    PlaceholderPage(const QString &text, QWidget *parent = nullptr)
        : PreferencesPage(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(note(text, this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &) override {}
    void store(AppSettingsValues &) const override {}
};

// Preferences -> Plugins: all plugins, enabled ones checked.
class PluginsPage : public PreferencesPage
{
    Q_OBJECT

public:
    // With a manager, plugins can be installed from a file and the user's own removed; both act
    // at once (copying or deleting files is not something to wait for OK).
    PluginsPage(PluginManager *manager, const std::vector<PluginManager::Info> &plugins, const QString &userDirectory,
                QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_manager(manager)
        , m_userDirectory(userDirectory)
        , m_list(new QTreeWidget(this))
    {
        m_list->setObjectName(QStringLiteral("pluginList"));
        m_list->setHeaderLabels({tr("Plugin"), tr("Description")});
        m_list->setRootIsDecorated(false);
        fill(plugins, {});
        m_list->resizeColumnToContents(0);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(m_list, 1);
        if (m_manager) {
            auto *buttons = new QHBoxLayout;
            m_install = new QPushButton(tr("&Install from File..."), this);
            m_install->setObjectName(QStringLiteral("installPlugin"));
            m_install->setToolTip(tr("Copies a plugin into your plugin folder and starts it"));
            m_remove = new QPushButton(tr("&Remove"), this);
            m_remove->setObjectName(QStringLiteral("removePlugin"));
            auto *open = new QPushButton(tr("Open &Folder"), this);
            open->setObjectName(QStringLiteral("openPluginFolder"));
            buttons->addWidget(m_install);
            buttons->addWidget(m_remove);
            buttons->addStretch();
            buttons->addWidget(open);
            layout->addLayout(buttons);
            connect(m_install, &QPushButton::clicked, this, [this] {
                const QString file = QFileDialog::getOpenFileName(this, tr("Install Plugin"), {}, libraryFilter());
                if (!file.isEmpty())
                    installFrom(file);
            });
            connect(m_remove, &QPushButton::clicked, this, &PluginsPage::removeSelected);
            connect(open, &QPushButton::clicked, this, [this] {
                QDir().mkpath(m_userDirectory);
                QDesktopServices::openUrl(QUrl::fromLocalFile(m_userDirectory));
            });
            connect(m_list, &QTreeWidget::currentItemChanged, this, &PluginsPage::updateButtons);
            updateButtons();
        }
        layout->addWidget(note(tr("Plugins are switched on or off when you press OK or Apply. They are loaded "
                                  "from the \"plugins\" folder next to w+ and from your user data folder (%1); "
                                  "installed plugins go there, each into a folder of its own. A plugin runs with "
                                  "your rights: install only plugins from people you trust.")
                                   .arg(QDir::toNativeSeparators(m_userDirectory)),
                               this));
    }
    void load(const AppSettingsValues &values) override
    {
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_list->topLevelItem(i);
            const bool disabled = values.disabledPlugins.contains(item->data(0, Qt::UserRole).toString());
            item->setCheckState(0, disabled ? Qt::Unchecked : Qt::Checked);
        }
    }
    void store(AppSettingsValues &values) const override
    {
        for (const QString &id : m_removedIds)
            values.disabledPlugins.removeAll(id);
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            const QTreeWidgetItem *item = m_list->topLevelItem(i);
            const QString id = item->data(0, Qt::UserRole).toString();
            values.disabledPlugins.removeAll(id);
            if (item->checkState(0) == Qt::Unchecked)
                values.disabledPlugins << id;
        }
    }

    // Installs the plugin `file` after asking (also used by tests, which answer the questions).
    void installFrom(const QString &file)
    {
        const PluginManager::Package package = PluginManager::inspect(file);
        if (!package.error.isEmpty()) {
            QMessageBox::warning(this, tr("Install Plugin"), package.error);
            return;
        }
        QMessageBox box(QMessageBox::Question, tr("Install Plugin"),
                        tr("Install %1 (%2, plugin API %3)?").arg(package.name, package.id, package.apiVersion),
                        QMessageBox::NoButton, this);
        box.setObjectName(QStringLiteral("installPluginQuestion"));
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText(tr("It is copied into your plugin folder and started at once. A plugin runs with your "
                                  "rights: install only plugins from people you trust."));
        QCheckBox *companions = nullptr;
        if (!package.companions.isEmpty()) {
            companions = new QCheckBox(tr("Also copy the other libraries in its folder (the plugin's own: %1)")
                                           .arg(package.companions.join(QStringLiteral(", "))),
                                       &box);
            companions->setObjectName(QStringLiteral("installPluginCompanions"));
            companions->setChecked(true);
            box.setCheckBox(companions);
        }
        QPushButton *install = box.addButton(tr("Install"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(install);
        box.exec();
        if (box.clickedButton() != install)
            return;
        QString error;
        if (!m_manager->install(package, companions && companions->isChecked(), m_userDirectory, &error)) {
            QMessageBox::warning(this, tr("Install Plugin"), tr("%1 was not installed: %2").arg(package.name, error));
            return;
        }
        m_removedIds.removeAll(package.id);
        refresh(package.id);
    }

private:
    static QString libraryFilter()
    {
#ifdef Q_OS_WIN
        return tr("Plugins (*.dll)");
#else
        return tr("Plugins (*.so)");
#endif
    }

    // The list from `plugins`; check marks the user changed stay as they are.
    void fill(const std::vector<PluginManager::Info> &plugins, const QHash<QString, Qt::CheckState> &kept)
    {
        m_list->clear();
        for (const PluginManager::Info &info : plugins) {
            QString description = info.description;
            if (!info.error.isEmpty())
                description = tr("Error: %1").arg(info.error);
            else if (!info.bundled && !info.file.isEmpty()) // the path only for plugins added by the user
                description += QLatin1Char('\n') + QDir::toNativeSeparators(info.file);
            auto *item = new QTreeWidgetItem(m_list, {info.name, description});
            item->setData(0, Qt::UserRole, info.id);
            item->setCheckState(0, kept.value(info.id, info.enabled ? Qt::Checked : Qt::Unchecked));
            item->setToolTip(1, description);
        }
    }

    void refresh(const QString &select)
    {
        QHash<QString, Qt::CheckState> kept;
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            const QTreeWidgetItem *item = m_list->topLevelItem(i);
            kept.insert(item->data(0, Qt::UserRole).toString(), item->checkState(0));
        }
        kept.remove(select); // a newly installed plugin runs
        fill(m_manager->plugins(), kept);
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            if (m_list->topLevelItem(i)->data(0, Qt::UserRole).toString() == select)
                m_list->setCurrentItem(m_list->topLevelItem(i));
        }
        updateButtons();
    }

    void updateButtons()
    {
        const QTreeWidgetItem *item = m_list->currentItem();
        const bool removable = item && m_manager->isRemovable(item->data(0, Qt::UserRole).toString(), m_userDirectory);
        m_remove->setEnabled(removable);
        m_remove->setText(removable ? tr("&Remove %1").arg(item->text(0)) : tr("&Remove"));
        m_remove->setToolTip(item && !removable ? tr("Only plugins in your own plugin folder can be removed") : QString());
    }

    void removeSelected()
    {
        const QTreeWidgetItem *item = m_list->currentItem();
        if (!item)
            return;
        const QString id = item->data(0, Qt::UserRole).toString();
        const QString name = item->text(0);
        QMessageBox box(QMessageBox::Question, tr("Remove Plugin"), tr("Remove %1?").arg(name), QMessageBox::NoButton, this);
        box.setObjectName(QStringLiteral("removePluginQuestion"));
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText(tr("The plugin is stopped and its files are deleted from your plugin folder. "
                                  "Its settings are kept."));
        QPushButton *remove = box.addButton(tr("Remove"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != remove)
            return;
        QString error;
        if (!m_manager->remove(id, m_userDirectory, &error)) {
            QMessageBox::warning(this, tr("Remove Plugin"), tr("%1 was not removed: %2").arg(name, error));
            return;
        }
        m_removedIds << id;
        refresh({});
    }

    PluginManager *m_manager;
    QString m_userDirectory;
    QTreeWidget *m_list;
    QPushButton *m_install = nullptr;
    QPushButton *m_remove = nullptr;
    QStringList m_removedIds;
};

// Shows a plugin's own settings page; applying it saves the plugin's settings.
class PluginSettingsAdapter : public PreferencesPage
{
public:
    PluginSettingsAdapter(PluginSettingsPage *page, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_page(page)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(page->widget());
    }
    ~PluginSettingsAdapter() override
    {
        // The widget is deleted as our child; delete the page object too if it is separate.
        if (dynamic_cast<QWidget *>(m_page) != m_page->widget())
            delete m_page;
    }
    void load(const AppSettingsValues &) override {}
    void store(AppSettingsValues &values) const override
    {
        // Key fields from PluginHost::createShortcutEdit not tied to the Keyboard Shortcuts page.
        for (const ShortcutEdit *edit : findChildren<ShortcutEdit *>()) {
            if (!edit->isTied())
                edit->store(values.shortcuts);
        }
        m_page->apply();
    }

private:
    PluginSettingsPage *m_page;
};

class GeneralPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit GeneralPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_language(new QComboBox(this))
        , m_detectEncoding(checkBox(QStringLiteral("detectEncoding"), tr("Detect the encoding of opened files"), this))
        , m_autoReload(checkBox(QStringLiteral("autoReload"),
                                tr("Reload them automatically if they have no unsaved changes in w+"), this))
        , m_singleInstance(checkBox(QStringLiteral("singleInstance"),
                                    tr("Open files in the running w+ instead of starting another one"), this))
        , m_remoteControl(checkBox(QStringLiteral("remoteControl"),
                                   tr("Allow control from the command line (scripts, AI tools such as Claude Code)"), this))
        , m_remoteMask(checkBox(QStringLiteral("remoteMask"),
                                tr("Mask passwords and words hidden by the BadWord filter in what they read"), this))
    {
        m_language->setObjectName(QStringLiteral("language"));
        m_language->addItem(tr("System language"), QString());
        for (const auto &[code, name] : availableLanguages())
            m_language->addItem(name, code);

        auto *language = new QGroupBox(tr("Language"), this);
        auto *languageForm = new QFormLayout(language);
        languageForm->addRow(tr("User interface:"), m_language);
        languageForm->addRow(note(tr("Takes effect after restarting w+."), language));
        // The user's own translations: a .ts file is read as it is.
        const QString own = userTranslationFolder();
        if (!own.isEmpty()) {
            auto *ownRow = new QHBoxLayout;
            ownRow->addWidget(note(tr("Own translations: put wplus_<code>.ts (or .qm) into your translation folder; "
                                      "the .ts files in the \"translations\" folder of w+ are a starting point."),
                                   language),
                              1);
            auto *open = new QPushButton(tr("Open &Folder"), language);
            open->setObjectName(QStringLiteral("openTranslationFolder"));
            connect(open, &QPushButton::clicked, this, [own] {
                QDir().mkpath(own);
                QDesktopServices::openUrl(QUrl::fromLocalFile(own));
            });
            ownRow->addWidget(open, 0, Qt::AlignTop);
            languageForm->addRow(ownRow);
        }

        auto *opening = new QGroupBox(tr("Opening files"), this);
        auto *openingLayout = new QVBoxLayout(opening);
        openingLayout->addWidget(m_singleInstance);
        openingLayout->addWidget(note(tr("Start w+ with --new-window for another window anyway."), opening));
        openingLayout->addWidget(m_detectEncoding);
        openingLayout->addWidget(note(tr("If the encoding cannot be detected, or detection is off, UTF-8 is used. "
                                         "A byte order mark (BOM) is always recognized."),
                                      opening));

        auto *external = new QGroupBox(tr("Files changed by other programs"), this);
        auto *externalLayout = new QVBoxLayout(external);
        externalLayout->addWidget(m_autoReload);
        externalLayout->addWidget(note(tr("Otherwise a bar above the document asks what to do. If only lines were "
                                          "appended (e.g. to a log file), only those are loaded."),
                                       external));

        auto *remote = new QGroupBox(tr("Command line"), this);
        auto *remoteLayout = new QVBoxLayout(remote);
        remoteLayout->addWidget(m_remoteControl);
        remoteLayout->addWidget(m_remoteMask);
        remoteLayout->addWidget(note(tr("\"wplus help\" lists the commands (wplus.com on Windows). Only programs of your "
                                        "own user account reach w+; there is no network port. Off: the command line only "
                                        "opens files."),
                                     remote));
        connect(m_remoteControl, &QCheckBox::toggled, m_remoteMask, &QWidget::setEnabled);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(language);
        layout->addWidget(opening);
        layout->addWidget(external);
        layout->addWidget(remote);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_remoteControl->setChecked(values.remoteControl);
        m_remoteMask->setChecked(values.remoteMask);
        m_remoteMask->setEnabled(values.remoteControl);
        m_language->setCurrentIndex(std::max(0, m_language->findData(values.language)));
        m_detectEncoding->setChecked(values.detectEncoding);
        m_singleInstance->setChecked(values.singleInstance);
        m_autoReload->setChecked(values.autoReload);
    }
    void store(AppSettingsValues &values) const override
    {
        values.language = m_language->currentData().toString();
        values.detectEncoding = m_detectEncoding->isChecked();
        values.singleInstance = m_singleInstance->isChecked();
        values.autoReload = m_autoReload->isChecked();
        values.remoteControl = m_remoteControl->isChecked();
        values.remoteMask = m_remoteMask->isChecked();
    }

private:
    QComboBox *m_language;
    QCheckBox *m_detectEncoding;
    QCheckBox *m_autoReload;
    QCheckBox *m_singleInstance;
    QCheckBox *m_remoteControl;
    QCheckBox *m_remoteMask;
};

// New Documents: how a new, empty document is saved.
class NewDocumentsPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit NewDocumentsPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_lineEnding(new QComboBox(this))
        , m_encoding(new QComboBox(this))
    {
        m_encoding->setObjectName(QStringLiteral("newDocumentEncoding"));
        for (const TextEncoding &encoding : supportedEncodings())
            m_encoding->addItem(encodingName(encoding), encodingKey(encoding));
        m_lineEnding->setObjectName(QStringLiteral("newDocumentLineEnding"));
        m_lineEnding->addItem(tr("Windows (CR LF)"), int(Document::LineEnding::CRLF));
        m_lineEnding->addItem(tr("Unix (LF)"), int(Document::LineEnding::LF));
        m_lineEnding->addItem(tr("Macintosh (CR)"), int(Document::LineEnding::CR));

        auto *newDocuments = new QGroupBox(tr("New documents"), this);
        auto *form = new QFormLayout(newDocuments);
        form->addRow(tr("Line ending:"), m_lineEnding);
        form->addRow(tr("Encoding:"), m_encoding);
        form->addRow(note(tr("Opened files keep their own line ending and encoding; the Encoding menu and the "
                             "status bar change them for one document."),
                          newDocuments));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(newDocuments);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_lineEnding->setCurrentIndex(m_lineEnding->findData(int(values.newDocumentLineEnding)));
        m_encoding->setCurrentIndex(m_encoding->findData(encodingKey(values.newDocumentEncoding)));
    }
    void store(AppSettingsValues &values) const override
    {
        values.newDocumentLineEnding = Document::LineEnding(m_lineEnding->currentData().toInt());
        values.newDocumentEncoding = encodingFromKey(m_encoding->currentData().toString()).value_or(TextEncoding{});
    }

private:
    QComboBox *m_lineEnding;
    QComboBox *m_encoding;
};

// Session: what is kept when w+ is closed, backups, recent files.
class SessionPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit SessionPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_restoreSession(checkBox(QStringLiteral("restoreSession"), tr("Reopen the files of the last session"), this))
        , m_backupUnsaved(checkBox(QStringLiteral("backupUnsaved"),
                                   tr("Keep unsaved changes when closing w+ (no question)"), this))
        , m_backupLimit(new QSpinBox(this))
        , m_backupDelay(new QSpinBox(this))
        , m_rememberMarks(checkBox(QStringLiteral("rememberMarks"), tr("Keep bookmarks and highlights"), this))
        , m_recentCount(new QSpinBox(this))
    {
        m_backupLimit->setObjectName(QStringLiteral("backupLimitMb"));
        m_backupLimit->setRange(AppSettings::kMinBackupLimitMb, AppSettings::kMaxBackupLimitMb);
        m_backupLimit->setSuffix(tr(" MB"));
        m_backupDelay->setObjectName(QStringLiteral("backupDelaySeconds"));
        m_backupDelay->setRange(1, 600);
        m_backupDelay->setSuffix(tr(" s"));
        m_recentCount->setObjectName(QStringLiteral("recentFilesCount"));
        m_recentCount->setRange(0, 50);
        m_recentCount->setSpecialValueText(tr("No list"));
        connect(m_restoreSession, &QCheckBox::toggled, m_backupUnsaved, &QWidget::setEnabled);
        connect(m_restoreSession, &QCheckBox::toggled, m_rememberMarks, &QWidget::setEnabled);

        auto *session = new QGroupBox(tr("Session"), this);
        auto *sessionLayout = new QVBoxLayout(session);
        sessionLayout->addWidget(m_restoreSession);
        sessionLayout->addWidget(m_backupUnsaved);
        sessionLayout->addWidget(m_rememberMarks);
        auto *limits = new QFormLayout;
        limits->addRow(tr("Back up unsaved documents up to:"), m_backupLimit);
        limits->addRow(tr("Back up after the last change:"), m_backupDelay);
        sessionLayout->addLayout(limits);
        sessionLayout->addWidget(note(tr("Unsaved changes are backed up shortly after each change, so they also "
                                         "survive a crash or a Windows shutdown. For larger documents w+ asks "
                                         "before closing, and can stop a shutdown until you decide."),
                                      session));

        auto *recent = new QGroupBox(tr("Recent files"), this);
        auto *recentForm = new QFormLayout(recent);
        recentForm->addRow(tr("Files in File > Recent Files:"), m_recentCount);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(session);
        layout->addWidget(recent);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_restoreSession->setChecked(values.restoreSession);
        m_backupUnsaved->setChecked(values.backupUnsaved);
        m_backupUnsaved->setEnabled(values.restoreSession);
        m_backupLimit->setValue(values.backupLimitMb);
        m_backupDelay->setValue(values.backupDelaySeconds);
        m_rememberMarks->setChecked(values.rememberMarks);
        m_rememberMarks->setEnabled(values.restoreSession);
        m_recentCount->setValue(values.recentFilesCount);
    }
    void store(AppSettingsValues &values) const override
    {
        values.restoreSession = m_restoreSession->isChecked();
        values.backupUnsaved = m_backupUnsaved->isChecked();
        values.backupLimitMb = m_backupLimit->value();
        values.backupDelaySeconds = m_backupDelay->value();
        values.rememberMarks = m_rememberMarks->isChecked();
        values.recentFilesCount = m_recentCount->value();
    }

private:
    QCheckBox *m_restoreSession;
    QCheckBox *m_backupUnsaved;
    QSpinBox *m_backupLimit;
    QSpinBox *m_backupDelay;
    QCheckBox *m_rememberMarks;
    QSpinBox *m_recentCount;
};

// Print: margins, header and footer, what is printed.
class PrintPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit PrintPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_lineNumbers(checkBox(QStringLiteral("printLineNumbers"), tr("Line numbers"), this))
        , m_colors(checkBox(QStringLiteral("printColors"), tr("Syntax colors (otherwise black text)"), this))
        , m_highlights(checkBox(QStringLiteral("printHighlights"), tr("Highlights (Edit > Highlight)"), this))
        , m_bookmarks(checkBox(QStringLiteral("printBookmarks"), tr("A mark in front of bookmarked lines"), this))
        , m_formFeed(checkBox(QStringLiteral("printFormFeed"), tr("A form feed character starts a new page"), this))
        , m_fontSize(new QDoubleSpinBox(this))
        , m_pageSize(new QComboBox(this))
    {
        const char *marginNames[] = {"printMarginTop", "printMarginBottom", "printMarginLeft", "printMarginRight"};
        for (int i = 0; i < 4; ++i) {
            m_margins[i] = new QSpinBox(this);
            m_margins[i]->setObjectName(QLatin1String(marginNames[i]));
            m_margins[i]->setRange(0, 100);
            m_margins[i]->setSuffix(tr(" mm"));
        }
        const char *bandNames[] = {"printHeaderLeft", "printHeaderCenter", "printHeaderRight",
                                   "printFooterLeft", "printFooterCenter", "printFooterRight"};
        for (int i = 0; i < 6; ++i) {
            m_bands[i] = new QLineEdit(this);
            m_bands[i]->setObjectName(QLatin1String(bandNames[i]));
        }
        m_fontSize->setObjectName(QStringLiteral("printFontPointSize"));
        m_fontSize->setRange(4, 36);
        m_fontSize->setDecimals(1);
        m_fontSize->setSuffix(tr(" pt"));
        m_pageSize->setObjectName(QStringLiteral("pdfPageSize"));
        for (const char *size : {"A4", "A3", "A5", "Letter", "Legal"})
            m_pageSize->addItem(QLatin1String(size), QLatin1String(size));

        auto *margins = new QGroupBox(tr("Margins"), this);
        auto *marginGrid = new QGridLayout(margins);
        marginGrid->addWidget(new QLabel(tr("Top:"), margins), 0, 0);
        marginGrid->addWidget(m_margins[0], 0, 1);
        marginGrid->addWidget(new QLabel(tr("Bottom:"), margins), 0, 2);
        marginGrid->addWidget(m_margins[1], 0, 3);
        marginGrid->addWidget(new QLabel(tr("Left:"), margins), 1, 0);
        marginGrid->addWidget(m_margins[2], 1, 1);
        marginGrid->addWidget(new QLabel(tr("Right:"), margins), 1, 2);
        marginGrid->addWidget(m_margins[3], 1, 3);

        auto *bands = new QGroupBox(tr("Header and footer"), this);
        auto *bandGrid = new QGridLayout(bands);
        bandGrid->addWidget(new QLabel(tr("Left"), bands), 0, 1);
        bandGrid->addWidget(new QLabel(tr("Center"), bands), 0, 2);
        bandGrid->addWidget(new QLabel(tr("Right"), bands), 0, 3);
        bandGrid->addWidget(new QLabel(tr("Header:"), bands), 1, 0);
        bandGrid->addWidget(new QLabel(tr("Footer:"), bands), 2, 0);
        for (int i = 0; i < 6; ++i)
            bandGrid->addWidget(m_bands[i], 1 + i / 3, 1 + i % 3);
        // Rich text: the & of the placeholders is shown as it is, not taken as a shortcut.
        QLabel *placeholders = note(tr("&f file name, &F full path, &p page, &P number of pages, &d date, &t time, && an "
                                       "ampersand. Empty parts print nothing.")
                                        .toHtmlEscaped(),
                                    bands);
        placeholders->setTextFormat(Qt::RichText);
        bandGrid->addWidget(placeholders, 3, 0, 1, 4);

        auto *content = new QGroupBox(tr("Printed with the text"), this);
        auto *contentLayout = new QVBoxLayout(content);
        for (QWidget *widget : std::initializer_list<QWidget *>{m_lineNumbers, m_colors, m_highlights, m_bookmarks, m_formFeed})
            contentLayout->addWidget(widget);
        auto *contentForm = new QFormLayout;
        contentForm->addRow(tr("Font size:"), m_fontSize);
        contentForm->addRow(tr("Paper of the PDF export:"), m_pageSize);
        contentLayout->addLayout(contentForm);
        contentLayout->addWidget(note(tr("The editor's font is used. Long lines are wrapped. The paper for printing is "
                                         "chosen in the print dialog."),
                                      content));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(margins);
        layout->addWidget(bands);
        layout->addWidget(content);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        const PrintSettings &p = values.print;
        const int margins[] = {p.marginTop, p.marginBottom, p.marginLeft, p.marginRight};
        for (int i = 0; i < 4; ++i)
            m_margins[i]->setValue(margins[i]);
        const QString bands[] = {p.headerLeft, p.headerCenter, p.headerRight, p.footerLeft, p.footerCenter, p.footerRight};
        for (int i = 0; i < 6; ++i)
            m_bands[i]->setText(bands[i]);
        m_lineNumbers->setChecked(p.lineNumbers);
        m_colors->setChecked(p.colors);
        m_highlights->setChecked(p.highlights);
        m_bookmarks->setChecked(p.bookmarks);
        m_formFeed->setChecked(p.formFeedBreaks);
        m_fontSize->setValue(p.fontPointSize);
        m_pageSize->setCurrentIndex(std::max(0, m_pageSize->findData(p.pdfPageSize)));
    }
    void store(AppSettingsValues &values) const override
    {
        PrintSettings &p = values.print;
        p.marginTop = m_margins[0]->value();
        p.marginBottom = m_margins[1]->value();
        p.marginLeft = m_margins[2]->value();
        p.marginRight = m_margins[3]->value();
        p.headerLeft = m_bands[0]->text();
        p.headerCenter = m_bands[1]->text();
        p.headerRight = m_bands[2]->text();
        p.footerLeft = m_bands[3]->text();
        p.footerCenter = m_bands[4]->text();
        p.footerRight = m_bands[5]->text();
        p.lineNumbers = m_lineNumbers->isChecked();
        p.colors = m_colors->isChecked();
        p.highlights = m_highlights->isChecked();
        p.bookmarks = m_bookmarks->isChecked();
        p.formFeedBreaks = m_formFeed->isChecked();
        p.fontPointSize = m_fontSize->value();
        p.pdfPageSize = m_pageSize->currentData().toString();
    }

private:
    QSpinBox *m_margins[4];
    QLineEdit *m_bands[6];
    QCheckBox *m_lineNumbers;
    QCheckBox *m_colors;
    QCheckBox *m_highlights;
    QCheckBox *m_bookmarks;
    QCheckBox *m_formFeed;
    QDoubleSpinBox *m_fontSize;
    QComboBox *m_pageSize;
};

// Search: the options the find dialog opens with, the search text, Find in Files.
// Git: the menu and the change bar against the last commit.
class GitPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit GitPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_enabled(checkBox(QStringLiteral("gitEnabled"), tr("Show the Git menu for documents in a Git repository"), this))
        , m_changeBar(checkBox(QStringLiteral("gitChangeBar"), tr("Change bar: mark the changes since the last commit"), this))
        , m_blame(checkBox(QStringLiteral("gitBlame"), tr("Over a line number: who changed the line last (blame)"), this))
        , m_protect(checkBox(QStringLiteral("gitProtect"),
                             tr("Do not run git in repositories whose own configuration starts programs"), this))
        , m_issueUrl(new QLineEdit(this))
    {
        m_issueUrl->setObjectName(QStringLiteral("gitIssueUrl"));
        m_issueUrl->setPlaceholderText(QStringLiteral("https://jira.example.com/browse/%1"));
        auto *box = new QGroupBox(tr("Git"), this);
        auto *form = new QFormLayout(box);
        form->addRow(m_enabled);
        form->addRow(m_changeBar);
        form->addRow(m_blame);
        form->addRow(m_protect);
        form->addRow(note(tr("A repository from a download or an archive can name programs in its .git/config (core.fsmonitor, "
                             "filters, textconv) that git starts as soon as w+ reads the repository, just by opening a file. "
                             "Your own git configuration is not affected."),
                          box));
        form->addRow(tr("Address of issue keys:"), m_issueUrl);
        form->addRow(note(tr("Keys like ABC-123 in commit messages link to this address, %1 is the key (e.g. Jira). "
                             "#123 links to the issues of the repository's server (GitHub, GitLab, Gitea)."),
                          box));
        form->addRow(note(tr("w+ uses the installed git program; without it, or outside a repository, there is no Git menu. "
                             "Added lines are green, changed ones blue, a red wedge marks deleted lines; lines not saved yet "
                             "stay orange. Passwords stay with git's credential manager."),
                          box));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(box);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_enabled->setChecked(values.gitEnabled);
        m_changeBar->setChecked(values.gitChangeBar);
        m_blame->setChecked(values.gitBlame);
        m_protect->setChecked(values.gitProtect);
        m_issueUrl->setText(values.gitIssueUrl);
    }
    void store(AppSettingsValues &values) const override
    {
        values.gitEnabled = m_enabled->isChecked();
        values.gitChangeBar = m_changeBar->isChecked();
        values.gitBlame = m_blame->isChecked();
        values.gitProtect = m_protect->isChecked();
        values.gitIssueUrl = m_issueUrl->text().trimmed();
    }

private:
    QCheckBox *m_enabled;
    QCheckBox *m_changeBar;
    QCheckBox *m_blame;
    QCheckBox *m_protect;
    QLineEdit *m_issueUrl;
};

// Preferences > Projects: what marks a project's top folder, for project macros and
// the folder tree.
class ProjectsPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ProjectsPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_strong(new QLineEdit(this))
        , m_weak(new QLineEdit(this))
    {
        m_strong->setObjectName(QStringLiteral("projectMarkersStrong"));
        m_weak->setObjectName(QStringLiteral("projectMarkersWeak"));
        m_strong->setPlaceholderText(ProjectMarkers::defaultStrongText());
        m_weak->setPlaceholderText(ProjectMarkers::defaultWeakText());
        auto *box = new QGroupBox(tr("Project folder"), this);
        auto *form = new QFormLayout(box);
        form->addRow(tr("Always a project:"), m_strong);
        form->addRow(tr("A project without the above:"), m_weak);
        form->addRow(note(tr("From a file's folder upward, the nearest folder with one of the first names is the "
                             "project (version control, IDE folders, solutions). Without one, the topmost folder of "
                             "an unbroken chain with one of the second names (build files) is taken. Names separated "
                             "by ';', with * and ? as wildcards; empty: the names shown. Your home folder is never a "
                             "project. Used by project macros (Macro menu) and the folder tree."),
                          box));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(box);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_strong->setText(values.projectMarkersStrong);
        m_weak->setText(values.projectMarkersWeak);
    }
    void store(AppSettingsValues &values) const override
    {
        values.projectMarkersStrong = m_strong->text().trimmed();
        values.projectMarkersWeak = m_weak->text().trimmed();
    }

private:
    QLineEdit *m_strong;
    QLineEdit *m_weak;
};

// Notes: where they are kept and who wrote them.
class NotesPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit NotesPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_show(checkBox(QStringLiteral("showNotes"), tr("Show the notes column beside the minimap"), this))
        , m_width(new QSpinBox(this))
        , m_storage(new QComboBox(this))
        , m_folder(new QLineEdit(this))
        , m_author(new QLineEdit(this))
    {
        m_width->setObjectName(QStringLiteral("notesWidth"));
        m_width->setRange(120, 600);
        m_width->setSuffix(tr(" px"));
        m_storage->setObjectName(QStringLiteral("notesStorage"));
        m_storage->addItem(tr("In my notes folder"), 0);
        m_storage->addItem(tr("In a .notes.wplus beside the file"), 1);
        m_folder->setObjectName(QStringLiteral("notesFolder"));
        m_folder->setPlaceholderText(tr("The notes folder in w+'s data folder"));
        m_author->setObjectName(QStringLiteral("notesAuthor"));
        m_author->setPlaceholderText(defaultNoteAuthor());
        auto *browse = new QPushButton(tr("Browse..."), this);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString folder = QFileDialog::getExistingDirectory(this, tr("Notes Folder"), m_folder->text());
            if (!folder.isEmpty())
                m_folder->setText(QDir::toNativeSeparators(folder));
        });
        auto *folderRow = new QHBoxLayout;
        folderRow->addWidget(m_folder, 1);
        folderRow->addWidget(browse);

        auto *view = new QGroupBox(tr("Notes column"), this);
        auto *viewForm = new QFormLayout(view);
        viewForm->addRow(m_show);
        viewForm->addRow(tr("Width:"), m_width);
        viewForm->addRow(note(tr("Lines with notes get a blue stripe at the line numbers, also while the column is "
                                 "hidden (View > Show Notes Column)."),
                              view));
        auto *files = new QGroupBox(tr("Notes files"), this);
        auto *form = new QFormLayout(files);
        form->addRow(tr("Save new notes:"), m_storage);
        form->addRow(tr("Notes folder:"), folderRow);
        form->addRow(tr("Author:"), m_author);
        form->addRow(note(tr("Notes are never written into the file itself. They are read from your notes folder "
                             "and from the nearest .notes.wplus in the file's folder or above it (one such file "
                             "holds the notes of several files); a changed note goes back where it came from. "
                             "With each note its line, column and marked text are kept, and with each file its "
                             "size and SHA-256, so a changed file is noticed and the notes are found again by "
                             "their text."),
                          files));
        form->addRow(note(tr("Markers (Edit > Markers) are kept the same way, in .marker.wplus files and the same "
                             "folder. Markers are printed, notes are not."),
                          files));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(view);
        layout->addWidget(files);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_show->setChecked(values.editor.showNotes);
        m_width->setValue(values.editor.notesWidth);
        m_storage->setCurrentIndex(std::clamp(values.notesStorage, 0, 1));
        m_folder->setText(QDir::toNativeSeparators(values.notesFolder));
        m_author->setText(values.notesAuthor);
    }
    void store(AppSettingsValues &values) const override
    {
        values.editor.showNotes = m_show->isChecked();
        values.editor.notesWidth = m_width->value();
        values.notesStorage = m_storage->currentData().toInt();
        values.notesFolder = QDir::fromNativeSeparators(m_folder->text().trimmed());
        values.notesAuthor = m_author->text().trimmed();
    }

private:
    QCheckBox *m_show;
    QSpinBox *m_width;
    QComboBox *m_storage;
    QLineEdit *m_folder;
    QLineEdit *m_author;
};

class SearchPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit SearchPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_remember(checkBox(QStringLiteral("rememberSearchOptions"), tr("Start with the options used last"), this))
        , m_mode(new QComboBox(this))
        , m_matchCase(checkBox(QStringLiteral("searchMatchCase"), tr("Match case"), this))
        , m_wholeWord(checkBox(QStringLiteral("searchWholeWord"), tr("Whole words only"), this))
        , m_wrapAround(checkBox(QStringLiteral("searchWrapAround"), tr("Wrap around"), this))
        , m_seed(new QComboBox(this))
        , m_history(new QSpinBox(this))
        , m_skipFolders(new QLineEdit(this))
        , m_maxFileSize(new QSpinBox(this))
        , m_internetUrl(new QLineEdit(this))
    {
        m_mode->setObjectName(QStringLiteral("searchMode"));
        m_internetUrl->setObjectName(QStringLiteral("internetSearchUrl"));
        m_internetUrl->setPlaceholderText(QStringLiteral("https://duckduckgo.com/?q=%s"));
        m_mode->addItem(tr("Normal"), int(SearchQuery::Mode::Normal));
        m_mode->addItem(tr("Extended (\\n, \\t, \\0, \\x..)"), int(SearchQuery::Mode::Extended));
        m_mode->addItem(tr("Regular expression"), int(SearchQuery::Mode::Regex));
        m_seed->setObjectName(QStringLiteral("searchSeed"));
        m_seed->addItem(tr("The selected text"), int(AppSettingsValues::SearchSeed::Selection));
        m_seed->addItem(tr("The selected text, or the word at the cursor"), int(AppSettingsValues::SearchSeed::SelectionOrWord));
        m_seed->addItem(tr("Nothing (the last search)"), int(AppSettingsValues::SearchSeed::Nothing));
        m_history->setObjectName(QStringLiteral("searchHistorySize"));
        m_history->setRange(1, 100);
        m_skipFolders->setObjectName(QStringLiteral("searchSkipFolders"));
        m_skipFolders->setPlaceholderText(tr("e.g. .git; node_modules; build*"));
        m_maxFileSize->setObjectName(QStringLiteral("searchMaxFileSizeMb"));
        m_maxFileSize->setRange(0, 1024 * 1024);
        m_maxFileSize->setSuffix(tr(" MB"));
        m_maxFileSize->setSpecialValueText(tr("No limit"));
        connect(m_remember, &QCheckBox::toggled, this, [this](bool remember) {
            for (QWidget *widget : std::initializer_list<QWidget *>{m_mode, m_matchCase, m_wholeWord, m_wrapAround})
                widget->setEnabled(!remember);
        });

        auto *options = new QGroupBox(tr("Find and replace"), this);
        auto *optionsForm = new QFormLayout(options);
        optionsForm->addRow(m_remember);
        optionsForm->addRow(tr("Otherwise search mode:"), m_mode);
        optionsForm->addRow(m_matchCase);
        optionsForm->addRow(m_wholeWord);
        optionsForm->addRow(m_wrapAround);
        optionsForm->addRow(tr("Search text when opening:"), m_seed);
        optionsForm->addRow(tr("Entries in the history lists:"), m_history);

        auto *files = new QGroupBox(tr("Find in Files"), this);
        auto *filesForm = new QFormLayout(files);
        filesForm->addRow(tr("Skip folders:"), m_skipFolders);
        filesForm->addRow(tr("Skip files larger than:"), m_maxFileSize);
        filesForm->addRow(note(tr("Folder names separated by ';', with * and ? as wildcards. Open documents are "
                                  "always searched in their current text."),
                               files));

        auto *internet = new QGroupBox(tr("Search on the Internet"), this);
        auto *internetForm = new QFormLayout(internet);
        internetForm->addRow(tr("Address:"), m_internetUrl);
        internetForm->addRow(note(tr("%s stands for the selected text or the word at the cursor."), internet));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(options);
        layout->addWidget(files);
        layout->addWidget(internet);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_remember->setChecked(values.rememberSearchOptions);
        m_mode->setCurrentIndex(std::max(0, m_mode->findData(values.searchMode)));
        m_matchCase->setChecked(values.searchMatchCase);
        m_wholeWord->setChecked(values.searchWholeWord);
        m_wrapAround->setChecked(values.searchWrapAround);
        for (QWidget *widget : std::initializer_list<QWidget *>{m_mode, m_matchCase, m_wholeWord, m_wrapAround})
            widget->setEnabled(!values.rememberSearchOptions);
        m_seed->setCurrentIndex(m_seed->findData(int(values.searchSeed)));
        m_history->setValue(values.searchHistorySize);
        m_skipFolders->setText(values.searchSkipFolders);
        m_maxFileSize->setValue(values.searchMaxFileSizeMb);
        m_internetUrl->setText(values.internetSearchUrl);
    }
    void store(AppSettingsValues &values) const override
    {
        values.rememberSearchOptions = m_remember->isChecked();
        values.searchMode = m_mode->currentData().toInt();
        values.searchMatchCase = m_matchCase->isChecked();
        values.searchWholeWord = m_wholeWord->isChecked();
        values.searchWrapAround = m_wrapAround->isChecked();
        values.searchSeed = AppSettingsValues::SearchSeed(m_seed->currentData().toInt());
        values.searchHistorySize = m_history->value();
        values.searchSkipFolders = m_skipFolders->text().trimmed();
        values.searchMaxFileSizeMb = m_maxFileSize->value();
        const QString url = m_internetUrl->text().trimmed();
        values.internetSearchUrl = url.contains(QStringLiteral("%s")) ? url : AppSettingsValues().internetSearchUrl;
    }

private:
    QCheckBox *m_remember;
    QComboBox *m_mode;
    QCheckBox *m_matchCase;
    QCheckBox *m_wholeWord;
    QCheckBox *m_wrapAround;
    QComboBox *m_seed;
    QSpinBox *m_history;
    QLineEdit *m_skipFolders;
    QSpinBox *m_maxFileSize;
    QLineEdit *m_internetUrl;
};

class ToolbarPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ToolbarPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_visible(checkBox(QStringLiteral("showToolbar"), tr("Show the toolbar"), this))
        , m_iconSize(new QComboBox(this))
    {
        m_iconSize->setObjectName(QStringLiteral("toolbarIconSize"));
        for (int size : {16, 24, 32})
            m_iconSize->addItem(tr("%1 px").arg(size), size);

        auto *form = new QFormLayout;
        form->addRow(m_visible);
        form->addRow(tr("Icon size:"), m_iconSize);
        auto *layout = new QVBoxLayout(this);
        layout->addLayout(form);
        layout->addWidget(note(tr("Choosing which buttons are shown will follow."), this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_visible->setChecked(values.showToolbar);
        m_iconSize->setCurrentIndex(m_iconSize->findData(values.toolbarIconSize));
    }
    void store(AppSettingsValues &values) const override
    {
        values.showToolbar = m_visible->isChecked();
        values.toolbarIconSize = m_iconSize->currentData().toInt();
    }

private:
    QCheckBox *m_visible;
    QComboBox *m_iconSize;
};

class AppearancePage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit AppearancePage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_iconTheme(new QComboBox(this))
        , m_defaultFont(checkBox(QStringLiteral("defaultFont"), tr("Use the default fixed-width font"), this))
        , m_font(new QFontComboBox(this))
        , m_fontSize(new QDoubleSpinBox(this))
    {
        m_iconTheme->setObjectName(QStringLiteral("iconTheme"));
        m_iconTheme->addItem(tr("Fugue (colored, 16 px)"), QStringLiteral("fugue"));
        m_iconTheme->addItem(tr("Tango (colored, 16/32 px)"), QStringLiteral("tango"));

        m_font->setObjectName(QStringLiteral("fontFamily"));
        m_font->setFontFilters(QFontComboBox::MonospacedFonts);
        m_fontSize->setObjectName(QStringLiteral("fontSize"));
        m_fontSize->setRange(4, 72);
        m_fontSize->setSingleStep(0.5);
        m_fontSize->setDecimals(1);
        m_fontSize->setSuffix(tr(" pt"));
        connect(m_defaultFont, &QCheckBox::toggled, m_font, &QWidget::setDisabled);

        auto *icons = new QGroupBox(tr("Icons"), this);
        auto *iconForm = new QFormLayout(icons);
        iconForm->addRow(tr("Icon theme:"), m_iconTheme);

        auto *editorFont = new QGroupBox(tr("Font of the text and the hex view"), this);
        auto *fontForm = new QFormLayout(editorFont);
        fontForm->addRow(m_defaultFont);
        fontForm->addRow(tr("Font:"), m_font);
        fontForm->addRow(tr("Size:"), m_fontSize);
        fontForm->addRow(note(tr("The hex view can have a font of its own (View > Hex View)."), editorFont));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(icons);
        layout->addWidget(editorFont);
        layout->addWidget(note(tr("Color themes, user-defined themes and dark mode will follow."), this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_iconTheme->setCurrentIndex(m_iconTheme->findData(values.iconTheme));
        m_defaultFont->setChecked(values.editor.fontFamily.isEmpty());
        m_font->setDisabled(values.editor.fontFamily.isEmpty());
        if (!values.editor.fontFamily.isEmpty())
            m_font->setCurrentFont(QFont(values.editor.fontFamily));
        m_fontSize->setValue(values.editor.fontPointSize);
    }
    void store(AppSettingsValues &values) const override
    {
        values.iconTheme = m_iconTheme->currentData().toString();
        values.editor.fontFamily = m_defaultFont->isChecked() ? QString() : m_font->currentFont().family();
        values.editor.fontPointSize = m_fontSize->value();
    }

private:
    QComboBox *m_iconTheme;
    QCheckBox *m_defaultFont;
    QFontComboBox *m_font;
    QDoubleSpinBox *m_fontSize;
};

// Typing: indentation, suggestions, the block around the caret and links.
class FormattingPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit FormattingPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_tabWidth(new QSpinBox(this))
        , m_tabInserts(new QComboBox(this))
        , m_autoCompletion(checkBox(QStringLiteral("autoCompletion"),
                                    tr("Show suggestions while typing (Ctrl+Space shows them at any time)"), this))
        , m_ghostText(checkBox(QStringLiteral("ghostText"),
                               tr("Show inline suggestions in grey (Tab accepts them)"), this))
        , m_highlightBlock(checkBox(QStringLiteral("highlightBlock"),
                                    tr("Highlight the block around the cursor and its brackets"), this))
        , m_clickableLinks(checkBox(QStringLiteral("clickableLinks"), tr("Open links with Ctrl+Click"), this))
        , m_linkUrls(checkBox(QStringLiteral("linkUrls"),
                              tr("Recognize web addresses in every text (http, https, ftp, mailto, file)"), this))
    {
        m_tabWidth->setObjectName(QStringLiteral("tabWidth"));
        m_tabWidth->setRange(AppSettings::kMinTabWidth, AppSettings::kMaxTabWidth);
        m_tabInserts->setObjectName(QStringLiteral("tabInserts"));
        m_tabInserts->addItem(tr("A tab character"), int(TabInserts::Tab));
        m_tabInserts->addItem(tr("The document's indentation"), int(TabInserts::Document));
        m_tabInserts->addItem(tr("Spaces up to the next tab stop"), int(TabInserts::Spaces));
        m_tabInserts->setToolTip(tr("The document's indentation: as its indented lines (tabs or a number of "
                                    "spaces), otherwise as its format or with spaces"));
        connect(m_clickableLinks, &QCheckBox::toggled, m_linkUrls, &QWidget::setEnabled);

        auto *indentation = new QGroupBox(tr("Indentation"), this);
        auto *form = new QFormLayout(indentation);
        form->addRow(tr("Tab width:"), m_tabWidth);
        form->addRow(tr("The Tab key inserts:"), m_tabInserts);

        auto *typing = new QGroupBox(tr("Suggestions"), this);
        auto *typingLayout = new QVBoxLayout(typing);
        typingLayout->addWidget(m_autoCompletion);
        typingLayout->addWidget(m_ghostText);

        auto *structure = new QGroupBox(tr("Structure and links"), this);
        auto *structureLayout = new QVBoxLayout(structure);
        structureLayout->addWidget(m_highlightBlock);
        structureLayout->addWidget(m_clickableLinks);
        structureLayout->addWidget(m_linkUrls);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(indentation);
        layout->addWidget(typing);
        layout->addWidget(structure);
        layout->addWidget(note(tr("Auto-Sign (closing brackets and quotes while typing) is on the View page and in "
                                  "the toolbar; what it does in detail on the Editor Behavior page."),
                               this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        const EditorSettings &e = values.editor;
        m_tabWidth->setValue(e.tabWidth);
        m_tabInserts->setCurrentIndex(m_tabInserts->findData(int(e.tabInserts)));
        m_autoCompletion->setChecked(e.autoCompletion);
        m_ghostText->setChecked(e.ghostText);
        m_highlightBlock->setChecked(e.highlightBlock);
        m_clickableLinks->setChecked(e.clickableLinks);
        m_linkUrls->setChecked(e.linkUrls);
        m_linkUrls->setEnabled(e.clickableLinks);
    }
    void store(AppSettingsValues &values) const override
    {
        EditorSettings &e = values.editor;
        e.tabWidth = m_tabWidth->value();
        e.tabInserts = TabInserts(m_tabInserts->currentData().toInt());
        e.autoCompletion = m_autoCompletion->isChecked();
        e.ghostText = m_ghostText->isChecked();
        e.highlightBlock = m_highlightBlock->isChecked();
        e.clickableLinks = m_clickableLinks->isChecked();
        e.linkUrls = m_linkUrls->isChecked();
    }

private:
    QSpinBox *m_tabWidth;
    QComboBox *m_tabInserts;
    QCheckBox *m_autoCompletion;
    QCheckBox *m_ghostText;
    QCheckBox *m_highlightBlock;
    QCheckBox *m_clickableLinks;
    QCheckBox *m_linkUrls;
};

// The texts of the editor behavior switches, by AppSettings::behaviorSwitches key: a
// short label (document types) and the whole sentence (check boxes, tooltips).
struct BehaviorText
{
    QString label;
    QString text;
};
BehaviorText behaviorText(const char *key)
{
    const QLatin1String k(key);
    const auto t = [](const char *text) { return QCoreApplication::translate("wplus::EditorBehaviorPage", text); };
    if (k == QLatin1String("closeBrackets"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close brackets:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close brackets: { [ ("))};
    if (k == QLatin1String("closeQuotes"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close quotes:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close quotes: \" and '"))};
    if (k == QLatin1String("closeTags"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close tags:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Close tags in XML and HTML: <a> gets </a>"))};
    if (k == QLatin1String("typeOverClosing"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Type over closing characters:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Type over closing characters: typing \" ) ] } in front of the same one steps over it"))};
    if (k == QLatin1String("enterLeavesValue"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Enter leaves the value:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Enter in front of the closing quote at the end of the line steps out of the value (JSON)"))};
    if (k == QLatin1String("addCommas"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Add commas:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Enter after a value adds the comma for the next entry"))};
    if (k == QLatin1String("enterOpensBlock"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Enter opens blocks:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Enter between brackets opens an indented block"))};
    if (k == QLatin1String("spaceAfterSeparators"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Spaces at : and =:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Add the space after \":\" and around \"=\""))};
    if (k == QLatin1String("backspaceRemovesPairs"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Backspace removes pairs:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Backspace in an empty pair such as {} or \"\" removes both"))};
    if (k == QLatin1String("smartHome"))
        return {t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Smart Home:")), t(QT_TRANSLATE_NOOP("wplus::EditorBehaviorPage", "Home goes to the first character of the line first, then to its start"))};
    return {QString::fromLatin1(key), QString::fromLatin1(key)};
}

// Formatting > Editor Behavior: what Auto-Sign does while typing, switch by switch.
class EditorBehaviorPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit EditorBehaviorPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
    {
        auto *typing = new QGroupBox(tr("While typing (with Auto-Sign switched on)"), this);
        auto *typingLayout = new QVBoxLayout(typing);
        auto *keys = new QGroupBox(tr("Keys"), this);
        auto *keysLayout = new QVBoxLayout(keys);
        for (const AppSettings::BehaviorSwitch &behavior : AppSettings::behaviorSwitches()) {
            QCheckBox *box = checkBox(QString::fromLatin1(behavior.key), behaviorText(behavior.key).text, this);
            (behavior.member == &EditorSettings::smartHome ? keysLayout : typingLayout)->addWidget(box);
            m_boxes.emplace_back(behavior.member, box);
        }
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(typing);
        layout->addWidget(keys);
        layout->addWidget(note(tr("Auto-Sign itself is switched in the toolbar and the Edit menu. Formatting > Document "
                                  "Types can change each switch for one type of document."),
                               this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        for (const auto &[member, box] : m_boxes)
            box->setChecked(values.editor.*member);
    }
    void store(AppSettingsValues &values) const override
    {
        for (const auto &[member, box] : m_boxes)
            values.editor.*member = box->isChecked();
    }

private:
    std::vector<std::pair<bool EditorSettings::*, QCheckBox *>> m_boxes;
};

// View: what applies to the text and the hex view (zoom, minimap); the views have sub-pages.
class ViewPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ViewPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_zoom(new QSpinBox(this))
        , m_minimap(checkBox(QStringLiteral("showMinimap"), tr("Show the minimap"), this))
        , m_minimapWidth(new QSpinBox(this))
    {
        m_zoom->setObjectName(QStringLiteral("zoomPercent"));
        m_zoom->setRange(EditorView::kMinZoom, EditorView::kMaxZoom);
        m_zoom->setSingleStep(EditorView::kZoomStep);
        m_zoom->setSuffix(tr(" %"));
        m_minimapWidth->setObjectName(QStringLiteral("minimapWidth"));
        m_minimapWidth->setRange(AppSettings::kMinMinimapWidth, AppSettings::kMaxMinimapWidth);
        m_minimapWidth->setSuffix(tr(" px"));
        connect(m_minimap, &QCheckBox::toggled, m_minimapWidth, &QWidget::setEnabled);

        auto *zoom = new QGroupBox(tr("Zoom"), this);
        auto *zoomForm = new QFormLayout(zoom);
        zoomForm->addRow(tr("Zoom:"), m_zoom);
        zoomForm->addRow(note(tr("For the text and the hex view; Ctrl+mouse wheel and Ctrl+Plus/Minus change it too."), zoom));

        auto *minimap = new QGroupBox(tr("Minimap"), this);
        auto *minimapForm = new QFormLayout(minimap);
        minimapForm->addRow(m_minimap);
        minimapForm->addRow(tr("Width:"), m_minimapWidth);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(zoom);
        layout->addWidget(minimap);
        layout->addWidget(note(tr("The text editor and the hex view have pages of their own below View; the font is "
                                  "under Appearance."),
                               this));
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_zoom->setValue(values.zoomPercent);
        m_minimap->setChecked(values.editor.showMinimap);
        m_minimapWidth->setValue(values.editor.minimapWidth);
        m_minimapWidth->setEnabled(values.editor.showMinimap);
    }
    void store(AppSettingsValues &values) const override
    {
        values.zoomPercent = m_zoom->value();
        values.editor.showMinimap = m_minimap->isChecked();
        values.editor.minimapWidth = m_minimapWidth->value();
    }

private:
    QSpinBox *m_zoom;
    QCheckBox *m_minimap;
    QSpinBox *m_minimapWidth;
};

// View > Text Editor: what the text editor shows, the cursor.
class TextEditorPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit TextEditorPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_lineNumbers(checkBox(QStringLiteral("showLineNumbers"), tr("Show line numbers"), this))
        , m_changeBar(checkBox(QStringLiteral("showChangeBar"), tr("Show the change bar"), this))
        , m_readingLineNumbers(checkBox(QStringLiteral("readingLineNumbers"), tr("Line numbers and change bar in the reading view"), this))
        , m_currentLine(checkBox(QStringLiteral("highlightCurrentLine"), tr("Highlight the current line"), this))
        , m_occurrences(checkBox(QStringLiteral("highlightOccurrences"),
                                 tr("Highlight other occurrences of the selected text"), this))
        , m_pageGuide(checkBox(QStringLiteral("showPageGuide"), tr("Show the page width guide"), this))
        , m_pageWidth(new QSpinBox(this))
        , m_wrapMode(new QComboBox(this))
        , m_wrapMarkers(checkBox(QStringLiteral("showWrapMarkers"), tr("Mark continued lines in the gutter"), this))
        , m_autoSign(checkBox(QStringLiteral("autoSign"),
                              tr("Auto-Sign: close brackets and quotes, indent and add commas while typing"), this))
        , m_hints(checkBox(QStringLiteral("showHints"),
                           tr("Show hints with a dotted underline (e.g. unknown variables in scripts)"), this))
        , m_inlayHints(checkBox(QStringLiteral("showInlayHints"), tr("Show the names of parameters in front of arguments"), this))
        , m_inlayWhere(new QComboBox(this))
        , m_autoFormat(checkBox(QStringLiteral("autoFormat"),
                                tr("Format structured files for display (e.g. minified JSON); the file is not changed"),
                                this))
        , m_whitespace(checkBox(QStringLiteral("showWhitespace"), tr("Show spaces and tabs"), this))
        , m_lineEndings(checkBox(QStringLiteral("showLineEndings"), tr("Show line endings"), this))
        , m_controlCharacters(checkBox(QStringLiteral("showControlCharacters"),
                                       tr("Show control characters (NUL, ESC, ...)"), this))
        , m_caretBlinking(checkBox(QStringLiteral("caretBlinking"), tr("Blinking cursor"), this))
        , m_caretWidth(new QSpinBox(this))
    {
        m_caretWidth->setObjectName(QStringLiteral("caretWidth"));
        m_caretWidth->setRange(1, 4);
        m_caretWidth->setSuffix(tr(" px"));
        m_pageWidth->setObjectName(QStringLiteral("pageWidthColumns"));
        m_pageWidth->setRange(AppSettings::kMinPageWidth, AppSettings::kMaxPageWidth);
        m_pageWidth->setSuffix(tr(" columns"));
        m_wrapMode->setObjectName(QStringLiteral("wrapMode"));
        m_wrapMode->addItem(tr("Off"), int(WrapMode::Off));
        m_wrapMode->addItem(tr("At the window width"), int(WrapMode::WindowWidth));
        m_wrapMode->addItem(tr("At the page width"), int(WrapMode::PageWidth));
        connect(m_pageGuide, &QCheckBox::toggled, m_pageWidth, &QWidget::setEnabled);
        m_inlayWhere->setObjectName(QStringLiteral("inlayHintsWhere"));
        m_inlayWhere->addItem(tr("On every line"), true);
        m_inlayWhere->addItem(tr("Only on the line with the cursor"), false);
        connect(m_inlayHints, &QCheckBox::toggled, m_inlayWhere, &QWidget::setEnabled);

        auto *editor = new QGroupBox(tr("Editor"), this);
        auto *editorLayout = new QVBoxLayout(editor);
        for (QWidget *widget : {m_lineNumbers, m_changeBar, m_readingLineNumbers, m_currentLine, m_occurrences, m_autoSign, m_hints,
                                m_inlayHints})
            editorLayout->addWidget(widget);
        auto *inlayRow = new QHBoxLayout;
        inlayRow->setContentsMargins(24, 0, 0, 0); // belongs to the box above
        auto *inlayLabel = new QLabel(tr("Where:"), editor);
        inlayLabel->setBuddy(m_inlayWhere);
        inlayRow->addWidget(inlayLabel);
        inlayRow->addWidget(m_inlayWhere);
        inlayRow->addStretch(1);
        editorLayout->addLayout(inlayRow);

        auto *caret = new QGroupBox(tr("Cursor"), this);
        auto *caretForm = new QFormLayout(caret);
        caretForm->addRow(m_caretBlinking);
        caretForm->addRow(tr("Width:"), m_caretWidth);

        auto *page = new QGroupBox(tr("Page width and word wrap"), this);
        auto *pageForm = new QFormLayout(page);
        pageForm->addRow(m_pageGuide);
        pageForm->addRow(tr("Page width:"), m_pageWidth);
        pageForm->addRow(tr("Word wrap:"), m_wrapMode);
        pageForm->addRow(m_wrapMarkers);
        pageForm->addRow(m_autoFormat);

        auto *invisible = new QGroupBox(tr("Invisible characters"), this);
        auto *invisibleLayout = new QVBoxLayout(invisible);
        for (QWidget *widget : {m_whitespace, m_lineEndings, m_controlCharacters})
            invisibleLayout->addWidget(widget);
        invisibleLayout->addWidget(note(tr("Bytes that are not valid in the encoding are always shown."), invisible));

        auto *layout = new QVBoxLayout(this);
        for (QWidget *group : {editor, caret, page, invisible})
            layout->addWidget(group);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        const EditorSettings &e = values.editor;
        m_lineNumbers->setChecked(e.showLineNumbers);
        m_changeBar->setChecked(e.showChangeBar);
        m_readingLineNumbers->setChecked(e.readingLineNumbers);
        m_currentLine->setChecked(e.highlightCurrentLine);
        m_occurrences->setChecked(e.highlightOccurrences);
        m_pageGuide->setChecked(e.showPageGuide);
        m_pageWidth->setValue(e.pageWidthColumns);
        m_pageWidth->setEnabled(e.showPageGuide);
        m_wrapMode->setCurrentIndex(m_wrapMode->findData(int(e.wrapMode)));
        m_wrapMarkers->setChecked(e.showWrapMarkers);
        m_autoFormat->setChecked(e.autoFormat);
        m_autoSign->setChecked(e.autoSign);
        m_hints->setChecked(e.showHints);
        m_inlayHints->setChecked(e.showInlayHints);
        m_inlayWhere->setCurrentIndex(m_inlayWhere->findData(e.inlayHintsAllLines));
        m_inlayWhere->setEnabled(e.showInlayHints);
        m_whitespace->setChecked(e.showWhitespace);
        m_lineEndings->setChecked(e.showLineEndings);
        m_controlCharacters->setChecked(e.showControlCharacters);
        m_caretBlinking->setChecked(e.caretBlinking);
        m_caretWidth->setValue(e.caretWidth);
    }
    void store(AppSettingsValues &values) const override
    {
        EditorSettings &e = values.editor;
        e.showLineNumbers = m_lineNumbers->isChecked();
        e.showChangeBar = m_changeBar->isChecked();
        e.readingLineNumbers = m_readingLineNumbers->isChecked();
        e.highlightCurrentLine = m_currentLine->isChecked();
        e.highlightOccurrences = m_occurrences->isChecked();
        e.showPageGuide = m_pageGuide->isChecked();
        e.pageWidthColumns = m_pageWidth->value();
        e.wrapMode = WrapMode(m_wrapMode->currentData().toInt());
        e.showWrapMarkers = m_wrapMarkers->isChecked();
        e.autoFormat = m_autoFormat->isChecked();
        e.autoSign = m_autoSign->isChecked();
        e.showHints = m_hints->isChecked();
        e.showInlayHints = m_inlayHints->isChecked();
        e.inlayHintsAllLines = m_inlayWhere->currentData().toBool();
        e.showWhitespace = m_whitespace->isChecked();
        e.showLineEndings = m_lineEndings->isChecked();
        e.showControlCharacters = m_controlCharacters->isChecked();
        e.caretBlinking = m_caretBlinking->isChecked();
        e.caretWidth = m_caretWidth->value();
    }

private:
    QCheckBox *m_lineNumbers;
    QCheckBox *m_changeBar;
    QCheckBox *m_readingLineNumbers;
    QCheckBox *m_currentLine;
    QCheckBox *m_occurrences;
    QCheckBox *m_pageGuide;
    QSpinBox *m_pageWidth;
    QComboBox *m_wrapMode;
    QCheckBox *m_wrapMarkers;
    QCheckBox *m_autoSign;
    QCheckBox *m_hints;
    QCheckBox *m_inlayHints;
    QComboBox *m_inlayWhere;
    QCheckBox *m_autoFormat;
    QCheckBox *m_whitespace;
    QCheckBox *m_lineEndings;
    QCheckBox *m_controlCharacters;
    QCheckBox *m_caretBlinking;
    QSpinBox *m_caretWidth;
};

// View → Graphic View: pictures with LoupeMediaBox.
class GraphicPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit GraphicPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_openPictures(checkBox(QStringLiteral("openPicturesInGraphic"),
                                  tr("Open pictures and videos in the graphic view (the text and hex views stay available)"), this))
        , m_compareMode(new QComboBox(this))
    {
        m_compareMode->setObjectName(QStringLiteral("imageCompareMode"));
        m_compareMode->addItem(tr("On layers: the second picture above the first, with an opacity"), QStringLiteral("layers"));
        m_compareMode->addItem(tr("Side by side: linked views (zoom, position and markers follow)"), QStringLiteral("parallel"));
        auto *compare = new QGroupBox(tr("Comparing pictures"), this);
        auto *compareForm = new QFormLayout(compare);
        compareForm->addRow(tr("Show two pictures:"), m_compareMode);
        compareForm->addRow(note(tr("The image toolbar switches between both while comparing; it also shows the "
                                    "difference as a gray picture and the differing pixels in red."),
                                 compare));
        // Quality: how the picture is scaled.
        const auto combo = [this](const char *name, const QList<std::pair<QString, QString>> &items) {
            auto *box = new QComboBox(this);
            box->setObjectName(QLatin1String(name));
            for (const auto &[text, key] : items)
                box->addItem(text, key);
            return box;
        };
        m_smoothing = combo("imageSmoothing", {{tr("Automatic: smooth when reduced, sharp edges when enlarged"), QStringLiteral("auto")},
                                               {tr("Always smooth"), QStringLiteral("smooth")}});
        m_pixelExact = checkBox(QStringLiteral("imagePixelExact"), tr("Pixel-exact: hard pixels at every zoom, no smoothing (also on the image toolbar)"), this);
        m_upscaling = checkBox(QStringLiteral("imageEnhancedUpscaling"), tr("Enlarged pictures: sharp-edged upscaling (else hard pixels)"), this);
        m_reduction = combo("imageReduction", {{tr("Fast"), QStringLiteral("fast")},
                                               {tr("Blended: no jumps while zooming"), QStringLiteral("blended")},
                                               {tr("Sharp (Lanczos, slower)"), QStringLiteral("sharp")}});
        m_checkerboard = checkBox(QStringLiteral("imageCheckerboard"), tr("Checkerboard behind transparent pixels (else white)"), this);
        m_doubleClick = checkBox(QStringLiteral("imageDoubleClickFits"), tr("A double click fits the picture to the window"), this);
        m_hardware = checkBox(QStringLiteral("imageHardwareDecoding"), tr("Decode videos on the graphics card where possible"), this);
        auto *quality = new QGroupBox(tr("Quality"), this);
        auto *qualityForm = new QFormLayout(quality);
        qualityForm->addRow(tr("Smoothing:"), m_smoothing);
        qualityForm->addRow(m_pixelExact);
        qualityForm->addRow(m_upscaling);
        qualityForm->addRow(tr("Reduced pictures:"), m_reduction);
        qualityForm->addRow(m_checkerboard);
        qualityForm->addRow(m_doubleClick);
        qualityForm->addRow(m_hardware);
        connect(m_pixelExact, &QCheckBox::toggled, this, [this](bool on) {
            m_smoothing->setEnabled(!on);
            m_upscaling->setEnabled(!on);
        });

        // The minimap.
        m_minimap = combo("imageMinimap", {{tr("While the picture is larger than the view"), QStringLiteral("zoomed")},
                                           {tr("Always"), QStringLiteral("always")},
                                           {tr("Never"), QStringLiteral("off")}});
        m_minimapCorner = combo("imageMinimapCorner", {{tr("Top right"), QStringLiteral("topRight")},
                                                       {tr("Top left"), QStringLiteral("topLeft")},
                                                       {tr("Bottom right"), QStringLiteral("bottomRight")},
                                                       {tr("Bottom left"), QStringLiteral("bottomLeft")}});
        m_minimapSize = new QSpinBox(this);
        m_minimapSize->setObjectName(QStringLiteral("imageMinimapSize"));
        m_minimapSize->setRange(60, 600);
        m_minimapSize->setSuffix(tr(" px"));
        auto *minimap = new QGroupBox(tr("Minimap"), this);
        auto *minimapForm = new QFormLayout(minimap);
        minimapForm->addRow(tr("Show:"), m_minimap);
        minimapForm->addRow(tr("Corner:"), m_minimapCorner);
        minimapForm->addRow(tr("Size:"), m_minimapSize);

        // Markers: Ctrl+click places one, Ctrl+right click removes the nearest.
        m_markerStyle = combo("imageMarkerStyle", {{tr("Crosshair"), QStringLiteral("crosshair")},
                                                   {tr("Cross"), QStringLiteral("cross")},
                                                   {tr("Ring"), QStringLiteral("circle")},
                                                   {tr("Dot"), QStringLiteral("dot")}});
        m_numbered = checkBox(QStringLiteral("imageNumberedMarkers"), tr("Numbered"), this);
        m_markerColors = checkBox(QStringLiteral("imageMarkerColors"), tr("Each marker in its own color"), this);
        auto *markers = new QGroupBox(tr("Markers"), this);
        auto *markersForm = new QFormLayout(markers);
        markersForm->addRow(tr("Style:"), m_markerStyle);
        markersForm->addRow(m_numbered);
        markersForm->addRow(m_markerColors);
        markersForm->addRow(note(tr("Ctrl+click places a marker, Ctrl+right click removes the nearest one; in marker mode "
                                    "(image toolbar) without Ctrl."),
                                 markers));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(m_openPictures);
        layout->addWidget(quality);
        layout->addWidget(minimap);
        layout->addWidget(markers);
        layout->addWidget(compare);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_openPictures->setChecked(values.openPicturesInGraphic);
        const auto select = [](QComboBox *box, const QString &key) { box->setCurrentIndex(std::max(0, box->findData(key))); };
        select(m_compareMode, values.imageCompareMode);
        select(m_smoothing, values.imageSmoothing);
        m_pixelExact->setChecked(values.imagePixelExact);
        m_smoothing->setEnabled(!values.imagePixelExact);
        m_upscaling->setEnabled(!values.imagePixelExact);
        m_upscaling->setChecked(values.imageEnhancedUpscaling);
        select(m_reduction, values.imageReduction);
        m_checkerboard->setChecked(values.imageCheckerboard);
        m_doubleClick->setChecked(values.imageDoubleClickFits);
        m_hardware->setChecked(values.imageHardwareDecoding);
        select(m_minimap, values.imageMinimap);
        select(m_minimapCorner, values.imageMinimapCorner);
        m_minimapSize->setValue(values.imageMinimapSize);
        select(m_markerStyle, values.imageMarkerStyle);
        m_numbered->setChecked(values.imageNumberedMarkers);
        m_markerColors->setChecked(values.imageMarkerColors);
    }
    void store(AppSettingsValues &values) const override
    {
        values.openPicturesInGraphic = m_openPictures->isChecked();
        values.imageCompareMode = m_compareMode->currentData().toString();
        values.imageSmoothing = m_smoothing->currentData().toString();
        values.imagePixelExact = m_pixelExact->isChecked();
        values.imageEnhancedUpscaling = m_upscaling->isChecked();
        values.imageReduction = m_reduction->currentData().toString();
        values.imageCheckerboard = m_checkerboard->isChecked();
        values.imageDoubleClickFits = m_doubleClick->isChecked();
        values.imageHardwareDecoding = m_hardware->isChecked();
        values.imageMinimap = m_minimap->currentData().toString();
        values.imageMinimapCorner = m_minimapCorner->currentData().toString();
        values.imageMinimapSize = m_minimapSize->value();
        values.imageMarkerStyle = m_markerStyle->currentData().toString();
        values.imageNumberedMarkers = m_numbered->isChecked();
        values.imageMarkerColors = m_markerColors->isChecked();
    }

private:
    QCheckBox *m_openPictures;
    QComboBox *m_compareMode;
    QComboBox *m_smoothing;
    QCheckBox *m_pixelExact;
    QCheckBox *m_upscaling;
    QComboBox *m_reduction;
    QCheckBox *m_checkerboard;
    QCheckBox *m_doubleClick;
    QCheckBox *m_hardware;
    QComboBox *m_minimap;
    QComboBox *m_minimapCorner;
    QSpinBox *m_minimapSize;
    QComboBox *m_markerStyle;
    QCheckBox *m_numbered;
    QCheckBox *m_markerColors;
};

// View → Hex View
class HexPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit HexPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_rowMode(new QComboBox(this))
        , m_bytesPerRow(new QSpinBox(this))
        , m_groupSize(new QComboBox(this))
        , m_charset(new QComboBox(this))
        , m_uppercase(checkBox(QStringLiteral("hexUppercase"), tr("Hex digits in upper case (A-F)"), this))
        , m_decimal(checkBox(QStringLiteral("hexDecimalOffsets"), tr("Offsets in decimal instead of hex"), this))
        , m_showText(checkBox(QStringLiteral("hexShowText"), tr("Show the text column"), this))
        , m_startOverwrite(checkBox(QStringLiteral("hexStartInOverwrite"),
                                    tr("Typing replaces bytes (overwrite mode; Insert switches)"), this))
        , m_showEntropy(checkBox(QStringLiteral("hexShowEntropy"),
                                 tr("Show the entropy bar (packed or encrypted parts in red)"), this))
        , m_showInspector(checkBox(QStringLiteral("showInspector"), tr("Show the data inspector with the hex view"), this))
        , m_inspectorOrder(new QComboBox(this))
        , m_ownFont(checkBox(QStringLiteral("hexOwnFont"), tr("Use a font of its own (otherwise the editor's font)"), this))
        , m_font(new QFontComboBox(this))
        , m_fontSize(new QDoubleSpinBox(this))
        , m_openBinary(checkBox(QStringLiteral("openBinaryInHex"),
                                tr("Open binary files (with NUL bytes) in the hex view"), this))
        , m_sections(checkBox(QStringLiteral("binarySections"),
                              tr("Color the sections of known binary formats (JPEG, PNG, EXE, ...)"), this))
        , m_autoTemplates(checkBox(QStringLiteral("autoTemplates"),
                                   tr("Apply 010 Editor templates from the structures folder by their File Mask and ID Bytes"), this))
    {
        m_rowMode->setObjectName(QStringLiteral("hexRowMode"));
        m_rowMode->addItem(tr("As many as the window width allows"), int(HexRowMode::WindowWidth));
        m_rowMode->addItem(tr("As many as the page width allows"), int(HexRowMode::PageWidth));
        m_rowMode->addItem(tr("A fixed number"), int(HexRowMode::Fixed));
        m_bytesPerRow->setObjectName(QStringLiteral("hexBytesPerRow"));
        m_bytesPerRow->setRange(1, 1024);
        m_bytesPerRow->setSuffix(tr(" bytes"));
        m_groupSize->setObjectName(QStringLiteral("hexGroupSize"));
        for (const int size : {1, 2, 4, 8})
            m_groupSize->addItem(tr("%n byte(s)", nullptr, size), size);
        connect(m_rowMode, &QComboBox::currentIndexChanged, this,
                [this] { m_bytesPerRow->setEnabled(HexRowMode(m_rowMode->currentData().toInt()) == HexRowMode::Fixed); });

        auto *rows = new QGroupBox(tr("Bytes per row"), this);
        auto *rowsForm = new QFormLayout(rows);
        rowsForm->addRow(tr("Bytes per row:"), m_rowMode);
        rowsForm->addRow(tr("Fixed number:"), m_bytesPerRow);
        rowsForm->addRow(tr("Group bytes:"), m_groupSize);
        rowsForm->addRow(note(tr("The page width is set under View."), rows));

        auto *display = new QGroupBox(tr("Display"), this);
        auto *displayLayout = new QVBoxLayout(display);
        for (QWidget *widget : {m_uppercase, m_decimal, m_showText, m_openBinary, m_sections, m_autoTemplates, m_startOverwrite, m_showEntropy})
            displayLayout->addWidget(widget);
        m_charset->setObjectName(QStringLiteral("hexTextCharset"));
        for (const QString &key : HexView::textCharsets())
            m_charset->addItem(HexView::textCharsetName(key), key);
        auto *charsetRow = new QFormLayout;
        charsetRow->addRow(tr("Characters in the text column:"), m_charset);
        displayLayout->addLayout(charsetRow);
        m_inspectorOrder->setObjectName(QStringLiteral("inspectorByteOrder"));
        m_inspectorOrder->addItem(tr("Automatic (from the file format)"), 0);
        m_inspectorOrder->addItem(tr("Little endian (Intel)"), 1);
        m_inspectorOrder->addItem(tr("Big endian (Motorola, network)"), 2);
        m_font->setObjectName(QStringLiteral("hexFontFamily"));
        m_font->setFontFilters(QFontComboBox::MonospacedFonts);
        m_fontSize->setObjectName(QStringLiteral("hexFontPointSize"));
        m_fontSize->setRange(4, 72);
        m_fontSize->setDecimals(1);
        m_fontSize->setSuffix(tr(" pt"));
        connect(m_ownFont, &QCheckBox::toggled, m_font, &QWidget::setEnabled);
        connect(m_ownFont, &QCheckBox::toggled, m_fontSize, &QWidget::setEnabled);
        auto *font = new QGroupBox(tr("Font"), this);
        auto *fontForm = new QFormLayout(font);
        fontForm->addRow(m_ownFont);
        fontForm->addRow(tr("Font:"), m_font);
        fontForm->addRow(tr("Size:"), m_fontSize);
        auto *inspector = new QGroupBox(tr("Data inspector"), this);
        auto *inspectorForm = new QFormLayout(inspector);
        inspectorForm->addRow(m_showInspector);
        inspectorForm->addRow(tr("Byte order:"), m_inspectorOrder);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(rows);
        layout->addWidget(display);
        layout->addWidget(font);
        layout->addWidget(inspector);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        const HexSettings &h = values.editor.hex;
        m_rowMode->setCurrentIndex(m_rowMode->findData(int(h.rowMode)));
        m_bytesPerRow->setValue(h.fixedBytesPerRow);
        m_bytesPerRow->setEnabled(h.rowMode == HexRowMode::Fixed);
        m_groupSize->setCurrentIndex(m_groupSize->findData(h.groupSize));
        m_uppercase->setChecked(h.uppercase);
        m_decimal->setChecked(h.decimalOffsets);
        m_showText->setChecked(h.showText);
        m_startOverwrite->setChecked(h.startInOverwrite);
        m_showEntropy->setChecked(h.showEntropy);
        m_charset->setCurrentIndex(std::max(0, m_charset->findData(h.textCharset)));
        m_ownFont->setChecked(h.ownFont);
        // Without a font of its own: the editor's, as a starting point when switching it on.
        const QFont shown(h.ownFont && !h.fontFamily.isEmpty() ? h.fontFamily : values.editor.fontFamily);
        if (!shown.family().isEmpty())
            m_font->setCurrentFont(shown);
        m_fontSize->setValue(h.ownFont ? h.fontPointSize : values.editor.fontPointSize);
        m_font->setEnabled(h.ownFont);
        m_fontSize->setEnabled(h.ownFont);
        m_showInspector->setChecked(values.showInspector);
        m_inspectorOrder->setCurrentIndex(m_inspectorOrder->findData(values.inspectorByteOrder));
        m_openBinary->setChecked(values.openBinaryInHex);
        m_sections->setChecked(values.editor.binarySections);
        m_autoTemplates->setChecked(values.autoTemplates);
    }
    void store(AppSettingsValues &values) const override
    {
        HexSettings &h = values.editor.hex;
        h.rowMode = HexRowMode(m_rowMode->currentData().toInt());
        h.fixedBytesPerRow = m_bytesPerRow->value();
        h.groupSize = m_groupSize->currentData().toInt();
        h.uppercase = m_uppercase->isChecked();
        h.decimalOffsets = m_decimal->isChecked();
        h.showText = m_showText->isChecked();
        h.startInOverwrite = m_startOverwrite->isChecked();
        h.showEntropy = m_showEntropy->isChecked();
        h.textCharset = m_charset->currentData().toString();
        h.ownFont = m_ownFont->isChecked();
        if (h.ownFont) {
            h.fontFamily = m_font->currentFont().family();
            h.fontPointSize = m_fontSize->value();
        }
        values.showInspector = m_showInspector->isChecked();
        values.inspectorByteOrder = m_inspectorOrder->currentData().toInt();
        values.openBinaryInHex = m_openBinary->isChecked();
        values.editor.binarySections = m_sections->isChecked();
        values.autoTemplates = m_autoTemplates->isChecked();
    }

private:
    QComboBox *m_rowMode;
    QSpinBox *m_bytesPerRow;
    QComboBox *m_groupSize;
    QComboBox *m_charset;
    QCheckBox *m_uppercase;
    QCheckBox *m_decimal;
    QCheckBox *m_showText;
    QCheckBox *m_startOverwrite;
    QCheckBox *m_showEntropy;
    QCheckBox *m_showInspector;
    QComboBox *m_inspectorOrder;
    QCheckBox *m_ownFont;
    QFontComboBox *m_font;
    QDoubleSpinBox *m_fontSize;
    QCheckBox *m_openBinary;
    QCheckBox *m_sections;
    QCheckBox *m_autoTemplates;
};

// The API menu: where secret variables are kept.
class ApiPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ApiPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_storage(new QComboBox(this))
    {
        m_storage->setObjectName(QStringLiteral("apiSecretStorage"));
        for (const auto kind : {ApiSecrets::Kind::Keychain, ApiSecrets::Kind::Vault, ApiSecrets::Kind::Session})
            if (ApiSecrets::isAvailable(kind))
                m_storage->addItem(ApiSecrets::displayName(kind), ApiSecrets::keyOf(kind));
        auto *group = new QGroupBox(tr("Secret variables (tokens, passwords, keys)"), this);
        auto *form = new QFormLayout(group);
        form->addRow(tr("&Keep them in:"), m_storage);
        form->addRow(note(tr("They never go into the API files or an export. Changing this moves the stored "
                             "secrets. The own vault is encrypted with a master password (Argon2id, "
                             "XChaCha20-Poly1305); it is asked once per session and cannot be recovered. Change "
                             "it or lock the vault under API → Environment."),
                          group));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(group);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        m_storage->setCurrentIndex(m_storage->findData(ApiSecrets::keyOf(ApiSecrets::kindOf(values.apiSecretStorage))));
    }
    void store(AppSettingsValues &values) const override
    {
        const QString key = m_storage->currentData().toString();
        // The default stays "" (follows the platform) until something else is chosen.
        if (key != ApiSecrets::keyOf(ApiSecrets::kindOf(values.apiSecretStorage)))
            values.apiSecretStorage = key;
    }

private:
    QComboBox *m_storage;
};


// Keyboard shortcuts: every command of the menu bar, filtered by text or key.
// A key that another command has is taken from it (the note below the list says so).
class ShortcutsPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ShortcutsPage(const QMenuBar *menus, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_filter(new QLineEdit(this))
        , m_list(new QTreeWidget(this))
        , m_key(new QKeySequenceEdit(this))
        , m_note(new QLabel(this))
    {
        for (const ShortcutMap::Command &command : ShortcutMap::commands(menus))
            m_commands.push_back({command.id, command.path, command.defaults});
        m_filter->setObjectName(QStringLiteral("shortcutFilter"));
        m_filter->setPlaceholderText(tr("Filter by command or key"));
        m_filter->setClearButtonEnabled(true);
        m_list->setObjectName(QStringLiteral("shortcutList"));
        m_list->setRootIsDecorated(false);
        m_list->setUniformRowHeights(true);
        m_list->setHeaderLabels({tr("Command"), tr("Shortcut")});
        m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_list->header()->setStretchLastSection(false);
        m_list->header()->resizeSection(1, 160);
        m_key->setObjectName(QStringLiteral("shortcutKey"));
        m_key->setMaximumSequenceLength(1);
        auto *clear = new QPushButton(tr("&None"), this);
        clear->setObjectName(QStringLiteral("shortcutNone"));
        auto *reset = new QPushButton(tr("&Default"), this);
        reset->setObjectName(QStringLiteral("shortcutDefault"));
        auto *resetAll = new QPushButton(tr("Reset &All"), this);
        resetAll->setObjectName(QStringLiteral("shortcutResetAll"));
        m_note->setObjectName(QStringLiteral("shortcutNote"));
        m_note->setWordWrap(true);

        auto *keyRow = new QHBoxLayout;
        keyRow->addWidget(new QLabel(tr("Shortcut:"), this));
        keyRow->addWidget(m_key, 1);
        keyRow->addWidget(clear);
        keyRow->addWidget(reset);
        keyRow->addStretch();
        keyRow->addWidget(resetAll);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_filter);
        layout->addWidget(m_list, 1);
        layout->addLayout(keyRow);
        layout->addWidget(m_note);
        layout->addWidget(note(tr("Select a command and press the keys. Commands of formats, plugins and "
                                  "API requests are listed while they are in a menu."),
                               this));

        connect(m_filter, &QLineEdit::textChanged, this, &ShortcutsPage::filter);
        connect(m_list, &QTreeWidget::currentItemChanged, this, [this] {
            const QSignalBlocker block(m_key);
            const int index = currentIndex();
            m_key->setEnabled(index >= 0);
            m_key->setKeySequence(index >= 0 ? effective(index).value(0) : QKeySequence());
        });
        connect(m_key, &QKeySequenceEdit::keySequenceChanged, this, [this](const QKeySequence &key) {
            if (!key.isEmpty())
                assign(currentIndex(), key);
        });
        connect(clear, &QPushButton::clicked, this, [this] { assign(currentIndex(), QKeySequence()); });
        connect(reset, &QPushButton::clicked, this, [this] {
            if (const int index = currentIndex(); index >= 0) {
                m_custom.remove(m_commands[size_t(index)].id);
                m_note->clear();
                refresh();
            }
        });
        connect(resetAll, &QPushButton::clicked, this, [this] {
            m_custom.clear();
            m_note->clear();
            refresh();
        });
    }

    void load(const AppSettingsValues &values) override
    {
        m_custom = values.shortcuts;
        refresh();
        if (m_list->topLevelItemCount() > 0 && !m_list->currentItem())
            m_list->setCurrentItem(m_list->topLevelItem(0));
    }
    void store(AppSettingsValues &values) const override
    {
        // Shortcuts of commands that are not in a menu now (another format's) are kept.
        values.shortcuts = m_custom;
    }

    // A key field on a plugin's page shows and changes the same shortcut as this page.
    void tie(ShortcutEdit *edit)
    {
        const int index = indexOf(edit->commandId());
        if (index < 0)
            return; // not listed here: the field saves its key itself
        edit->setTied(true);
        m_edits.push_back(edit);
        edit->showKey(effective(index).value(0));
        connect(edit, &QKeySequenceEdit::keySequenceChanged, this, [this, edit](const QKeySequence &key) {
            assign(indexOf(edit->commandId()), key);
        });
    }

private:
    struct Entry
    {
        QString id;
        QString path;
        QList<QKeySequence> defaults;
    };

    int currentIndex() const
    {
        const QTreeWidgetItem *item = m_list->currentItem();
        return item ? item->data(0, Qt::UserRole).toInt() : -1;
    }

    QList<QKeySequence> effective(int index) const
    {
        const Entry &entry = m_commands[size_t(index)];
        const auto it = m_custom.find(entry.id);
        if (it == m_custom.end())
            return entry.defaults;
        return it->isEmpty() ? QList<QKeySequence>{} : QList<QKeySequence>{QKeySequence::fromString(*it, QKeySequence::PortableText)};
    }

    void assign(int index, const QKeySequence &key)
    {
        if (index < 0)
            return;
        const Entry &entry = m_commands[size_t(index)];
        QStringList taken;
        if (!key.isEmpty()) {
            for (size_t other = 0; other < m_commands.size(); ++other) {
                if (int(other) != index && effective(int(other)).contains(key)) {
                    m_custom.insert(m_commands[other].id, QString());
                    taken << m_commands[other].path;
                }
            }
        }
        if (entry.defaults == QList<QKeySequence>{key} || (key.isEmpty() && entry.defaults.isEmpty()))
            m_custom.remove(entry.id);
        else
            m_custom.insert(entry.id, key.toString(QKeySequence::PortableText));
        m_note->setText(taken.isEmpty() ? QString()
                                        : tr("%1 was removed from: %2")
                                              .arg(key.toString(QKeySequence::NativeText), taken.join(QStringLiteral(", "))));
        refresh();
    }

    void refresh()
    {
        const int current = currentIndex();
        const QSignalBlocker block(m_list);
        m_list->clear();
        QTreeWidgetItem *select = nullptr;
        for (size_t i = 0; i < m_commands.size(); ++i) {
            const QString keys = QKeySequence::listToString(effective(int(i)), QKeySequence::NativeText);
            auto *item = new QTreeWidgetItem(m_list, {m_commands[i].path, keys});
            item->setData(0, Qt::UserRole, int(i));
            item->setToolTip(0, m_commands[i].id);
            if (m_custom.contains(m_commands[i].id)) { // changed by the user
                QFont bold = item->font(0);
                bold.setBold(true);
                item->setFont(0, bold);
                item->setFont(1, bold);
            }
            if (int(i) == current)
                select = item;
        }
        filter();
        if (select)
            m_list->setCurrentItem(select);
        const QSignalBlocker blockKey(m_key);
        m_key->setKeySequence(current >= 0 ? effective(current).value(0) : QKeySequence());
        for (const QPointer<ShortcutEdit> &edit : m_edits) {
            if (edit)
                edit->showKey(effective(indexOf(edit->commandId())).value(0));
        }
    }

    int indexOf(const QString &id) const
    {
        for (size_t i = 0; i < m_commands.size(); ++i) {
            if (m_commands[i].id == id)
                return int(i);
        }
        return -1;
    }

    void filter()
    {
        const QString text = m_filter->text().trimmed();
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_list->topLevelItem(i);
            item->setHidden(!text.isEmpty() && !item->text(0).contains(text, Qt::CaseInsensitive)
                            && !item->text(1).contains(text, Qt::CaseInsensitive));
        }
    }

    QLineEdit *m_filter;
    QTreeWidget *m_list;
    QKeySequenceEdit *m_key;
    QLabel *m_note;
    std::vector<Entry> m_commands;
    QMap<QString, QString> m_custom;
    std::vector<QPointer<ShortcutEdit>> m_edits; // key fields of plugins' pages (tie())
};


// Spelling: on/off, the languages (download and remove dictionaries), what is
// checked in code, the user's own words, where dictionaries come from.
class SpellingPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit SpellingPage(const QString &dataDirectory, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_dataDirectory(dataDirectory)
        , m_enabled(checkBox(QStringLiteral("spellEnabled"), tr("Check spelling while typing"), this))
        , m_grammar(checkBox(QStringLiteral("spellGrammar"),
                             tr("Check grammar (repeated words, spaces around punctuation, capitals after a sentence)"), this))
        , m_languages(new QTreeWidget(this))
        , m_download(new QPushButton(tr("&Download"), this))
        , m_remove(new QPushButton(tr("&Remove"), this))
        , m_status(new QLabel(this))
        , m_strings(checkBox(QStringLiteral("spellStrings"), tr("Text in strings (only strings with text, not names such as \"user_id\")"), this))
        , m_comments(checkBox(QStringLiteral("spellComments"), tr("Comments"), this))
        , m_capitals(checkBox(QStringLiteral("spellSkipCapitals"), tr("Skip words in capitals (HTTP, TODO)"), this))
        , m_words(new QPlainTextEdit(this))
        , m_source(new QLineEdit(this))
        , m_downloads(new SpellDownloads(dataDirectory, this))
    {
        m_languages->setObjectName(QStringLiteral("spellLanguages"));
        m_languages->setRootIsDecorated(false);
        m_languages->setHeaderLabels({tr("Language"), tr("Dictionary")});
        m_languages->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_languages->header()->setStretchLastSection(false);
        m_languages->header()->resizeSection(1, 140);
        m_languages->setMinimumHeight(180);
        m_download->setObjectName(QStringLiteral("spellDownload"));
        m_remove->setObjectName(QStringLiteral("spellRemove"));
        m_status->setObjectName(QStringLiteral("spellStatus"));
        m_status->setWordWrap(true);
        m_words->setObjectName(QStringLiteral("spellUserWords"));
        m_words->setPlaceholderText(tr("One word per line"));
        m_words->setMaximumHeight(110);
        m_source->setObjectName(QStringLiteral("spellSource"));
        m_source->setPlaceholderText(SpellDownloads::defaultSource());

        auto *languages = new QGroupBox(tr("Languages"), this);
        auto *languagesLayout = new QVBoxLayout(languages);
        languagesLayout->addWidget(m_languages);
        auto *buttons = new QHBoxLayout;
        buttons->addWidget(m_download);
        buttons->addWidget(m_remove);
        buttons->addStretch();
        languagesLayout->addLayout(buttons);
        languagesLayout->addWidget(m_status);
        languagesLayout->addWidget(note(tr("Ticked languages are checked; a word is right if one of them knows it. "
                                           "None ticked: the system's language and English. Chinese has no dictionary "
                                           "and is not checked."),
                                        languages));

        auto *code = new QGroupBox(tr("In program code and data files"), this);
        auto *codeLayout = new QVBoxLayout(code);
        codeLayout->addWidget(m_strings);
        codeLayout->addWidget(m_comments);
        codeLayout->addWidget(m_capitals);

        auto *own = new QGroupBox(tr("Own words"), this);
        auto *ownLayout = new QVBoxLayout(own);
        ownLayout->addWidget(m_words);

        // Offline mode: nothing is downloaded; dictionaries are copied into a folder.
        m_offlineNote = note(QString(), languages);
        m_offlineNote->setObjectName(QStringLiteral("spellOfflineNote"));
        m_offlineNote->setTextInteractionFlags(Qt::TextSelectableByMouse);
        languagesLayout->addWidget(m_offlineNote);

        auto *source = new QGroupBox(tr("Download"), this);
        m_sourceBox = source;
        auto *sourceForm = new QFormLayout(source);
        sourceForm->addRow(tr("Address:"), m_source);
        sourceForm->addRow(note(tr("%1 stands for the language. The dictionaries are Hunspell files from LibreOffice "
                                   "and others; their licenses differ (GPL, LGPL, MPL, BSD ...) and are kept next to "
                                   "each dictionary. Only the dictionary is fetched; nothing is sent."),
                                source));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_enabled);
        layout->addWidget(m_grammar);
        layout->addWidget(languages, 1);
        layout->addWidget(code);
        layout->addWidget(own);
        layout->addWidget(source);

        connect(m_languages, &QTreeWidget::currentItemChanged, this, &SpellingPage::updateButtons);
        connect(m_languages, &QTreeWidget::itemChanged, this, [this] { m_touched = true; });
        connect(m_download, &QPushButton::clicked, this, [this] {
            const QString id = currentId();
            if (id.isEmpty())
                return;
            const QString pattern = m_source->text().trimmed();
            m_downloads->setSource(pattern.contains(QStringLiteral("%1")) ? pattern : SpellDownloads::defaultSource());
            m_status->setText(tr("Downloading %1 ...").arg(SpellDictionaries::displayName(id)));
            m_downloads->download(id);
            refresh();
        });
        connect(m_remove, &QPushButton::clicked, this, [this] {
            const QString id = currentId();
            if (!id.isEmpty() && m_downloads->remove(id))
                m_status->setText(tr("%1 removed.").arg(SpellDictionaries::displayName(id)));
            refresh();
        });
        connect(m_downloads, &SpellDownloads::finished, this, [this](const QString &id, bool ok, const QString &error) {
            m_status->setText(ok ? tr("%1 is installed.").arg(SpellDictionaries::displayName(id))
                                 : tr("%1 could not be downloaded: %2").arg(SpellDictionaries::displayName(id), error));
            if (ok) { // tick what was just downloaded
                m_chosen << id;
                m_touched = true;
            }
            refresh();
        });
    }

    void load(const AppSettingsValues &values) override
    {
        setOffline(values.offline);
        m_enabled->setChecked(values.spellEnabled);
        m_grammar->setChecked(values.spellGrammar);
        m_strings->setChecked(values.spellStrings);
        m_comments->setChecked(values.spellComments);
        m_capitals->setChecked(values.spellSkipCapitals);
        m_source->setText(values.spellDownloadSource);
        m_words->setPlainText(SpellDictionaries::userWords(m_dataDirectory).join(QLatin1Char('\n')));
        m_explicit = values.spellLanguages;
        m_chosen.clear();
        for (const SpellLanguage &language : SpellDictionaries::languagesFor(m_dataDirectory, values.spellLanguages))
            m_chosen << language.id;
        m_touched = false;
        // refresh() keeps the ticks of the rows shown: these are older (setOffline above built
        // them without the loaded languages) and would untick every chosen language.
        m_languages->clear();
        refresh();
    }
    void store(AppSettingsValues &values) const override
    {
        values.spellEnabled = m_enabled->isChecked();
        values.spellGrammar = m_grammar->isChecked();
        values.spellStrings = m_strings->isChecked();
        values.spellComments = m_comments->isChecked();
        values.spellSkipCapitals = m_capitals->isChecked();
        const QString source = m_source->text().trimmed();
        values.spellDownloadSource = source.contains(QStringLiteral("%1")) ? source : QString();
        if (m_touched) {
            QStringList chosen;
            for (int i = 0; i < m_languages->topLevelItemCount(); ++i) {
                const QTreeWidgetItem *item = m_languages->topLevelItem(i);
                if (item->checkState(0) == Qt::Checked)
                    chosen << item->data(0, Qt::UserRole).toString();
            }
            values.spellLanguages = chosen;
        } else {
            values.spellLanguages = m_explicit; // untouched: stays "automatic" if it was
        }
        QStringList words;
        for (const QString &line : m_words->toPlainText().split(QLatin1Char('\n'))) {
            if (!line.trimmed().isEmpty())
                words << line.trimmed();
        }
        if (words != SpellDictionaries::userWords(m_dataDirectory))
            SpellDictionaries::setUserWords(m_dataDirectory, words);
    }

    // Preferences > Network switches it while the dialog is open.
    void setOffline(bool offline)
    {
        m_offline = offline;
        m_download->setVisible(!offline);
        m_sourceBox->setVisible(!offline);
        QStringList folders{QDir::toNativeSeparators(SpellDictionaries::folder(m_dataDirectory))};
        if (const QString bundled = SpellDictionaries::bundledFolder(); !bundled.isEmpty())
            folders << QDir::toNativeSeparators(bundled);
        m_offlineNote->setText(tr("Offline mode: dictionaries are not downloaded. More languages can be copied into "
                                  "one of these folders (a folder per language with index.aff and index.dic):\n%1")
                                   .arg(folders.join(QLatin1Char('\n'))));
        m_offlineNote->setVisible(offline);
        refresh();
    }

private:
    QString currentId() const
    {
        const QTreeWidgetItem *item = m_languages->currentItem();
        return item ? item->data(0, Qt::UserRole).toString() : QString();
    }

    // Installed languages first (tickable), then the ones that can be downloaded.
    void refresh()
    {
        // Keep the ticks the user set.
        for (int i = 0; i < m_languages->topLevelItemCount(); ++i) {
            const QTreeWidgetItem *item = m_languages->topLevelItem(i);
            const QString id = item->data(0, Qt::UserRole).toString();
            if (item->flags() & Qt::ItemIsUserCheckable) {
                if (item->checkState(0) == Qt::Checked && !m_chosen.contains(id))
                    m_chosen << id;
                else if (item->checkState(0) != Qt::Checked)
                    m_chosen.removeAll(id);
            }
        }
        const QString current = currentId();
        const QSignalBlocker block(m_languages);
        m_languages->clear();
        const QStringList installed = SpellDictionaries::installed(m_dataDirectory);
        QStringList ids = installed;
        for (const QString &id : m_offline ? QStringList() : SpellDownloads::catalog()) {
            if (!ids.contains(id))
                ids << id;
        }
        for (const QString &id : ids) {
            const bool have = installed.contains(id);
            auto *item = new QTreeWidgetItem(m_languages);
            item->setText(0, SpellDictionaries::displayName(id) + QStringLiteral(" (") + id + QLatin1Char(')'));
            item->setData(0, Qt::UserRole, id);
            item->setText(1, m_downloads->isDownloading(id)                         ? tr("Downloading ...")
                             : !have                                                ? tr("Not installed")
                             : SpellDictionaries::isUsers(m_dataDirectory, id) ? tr("Installed")
                                                                                    : tr("Comes with w+"));
            if (have) {
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(0, m_chosen.contains(id) ? Qt::Checked : Qt::Unchecked);
            } else { // tree items can be ticked by default: not before the dictionary is there
                item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
                item->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
            }
            if (id == current)
                m_languages->setCurrentItem(item);
        }
        updateButtons();
    }

    void updateButtons()
    {
        const QString id = currentId();
        const bool have = !id.isEmpty() && SpellDictionaries::installed(m_dataDirectory).contains(id);
        m_download->setEnabled(!m_offline && !id.isEmpty() && !m_downloads->isDownloading(id));
        m_download->setText(have ? tr("Download &Again") : tr("&Download"));
        // Only the user's own copy can be removed; the dictionaries that come with w+ stay.
        m_remove->setEnabled(have && SpellDictionaries::isUsers(m_dataDirectory, id));
    }

    QString m_dataDirectory;
    QCheckBox *m_enabled;
    QCheckBox *m_grammar;
    QTreeWidget *m_languages;
    QPushButton *m_download;
    QPushButton *m_remove;
    QLabel *m_status;
    QCheckBox *m_strings;
    QCheckBox *m_comments;
    QCheckBox *m_capitals;
    QPlainTextEdit *m_words;
    QLineEdit *m_source;
    QGroupBox *m_sourceBox = nullptr;
    QLabel *m_offlineNote = nullptr;
    SpellDownloads *m_downloads;
    QStringList m_chosen;   // ticked languages
    QStringList m_explicit; // the setting as loaded
    bool m_touched = false;
    bool m_offline = false;
};

// Formatting > Schemas: checks and completion from JSON Schemas and XSDs.
class SchemaPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit SchemaPage(const QString &dataDirectory, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_enabled(checkBox(QStringLiteral("schemaEnabled"), tr("Check JSON, YAML and XML files against their schema (JSON Schema, XSD)"), this))
        , m_catalog(checkBox(QStringLiteral("schemaCatalog"),
                             tr("Find the schema by the file name (e.g. package.json, composer.json, docker-compose.yml, pom.xml, .csproj)"), this))
        , m_mappings(new QPlainTextEdit(this))
        , m_hosts(new QLineEdit(this))
    {
        m_mappings->setObjectName(QStringLiteral("schemaMappings"));
        m_hosts->setObjectName(QStringLiteral("schemaHosts"));
        m_hosts->setPlaceholderText(QStringLiteral("schemas.example.com, intranet"));
        m_mappings->setPlaceholderText(QStringLiteral("config/*.json = my-config.schema.json\n**/deploy/*.yaml = https://example.com/deploy.json\n*.app.xml = app.xsd"));
        auto *assigned = new QGroupBox(tr("Own assignments (before the catalog)"), this);
        auto *assignedLayout = new QVBoxLayout(assigned);
        assignedLayout->addWidget(m_mappings);
        assignedLayout->addWidget(note(tr("One per line: file pattern = schema. The schema is a file (relative paths: in %1) or "
                                          "an address; a .xsd is an XML Schema for XML files. What the document names itself "
                                          "comes first: \"$schema\" (JSON), \"# yaml-language-server: $schema=...\" (YAML), "
                                          "xsi:schemaLocation (XML).")
                                           .arg(QDir::toNativeSeparators(dataDirectory + QStringLiteral("/schemas"))),
                                       assigned));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_enabled);
        layout->addWidget(m_catalog);
        layout->addWidget(assigned, 1);
        auto *hosts = new QFormLayout;
        hosts->addRow(tr("Download without asking from:"), m_hosts);
        layout->addLayout(hosts);
        layout->addWidget(note(tr("A schema that a document names itself is downloaded without asking only from %1 and the "
                                  "servers above; for others w+ asks first, because the download tells the server that the "
                                  "file was opened. The schemas of the catalog and of your assignments are always loaded.")
                                   .arg(SchemaLibrary::kTrustedHosts.join(QStringLiteral(", "))),
                               this));
        layout->addWidget(note(tr("Mismatches are marked as warnings; keys and values of the schema are offered first when "
                                  "completing, and the mouse over a key shows its description. Common schemas come with "
                                  "w+; online, others are downloaded when a document needs them and kept, in offline mode "
                                  "never."),
                               this));
        connect(m_enabled, &QCheckBox::toggled, this, [this](bool on) {
            m_catalog->setEnabled(on);
            m_mappings->setEnabled(on);
            m_hosts->setEnabled(on);
        });
    }

    void load(const AppSettingsValues &values) override
    {
        m_enabled->setChecked(values.schemaEnabled);
        m_catalog->setChecked(values.schemaCatalog);
        QStringList lines;
        for (const QString &mapping : values.schemaMappings)
            lines << mapping.section(QLatin1Char('\t'), 0, 0) + QStringLiteral(" = ") + mapping.section(QLatin1Char('\t'), 1);
        m_mappings->setPlainText(lines.join(QLatin1Char('\n')));
        m_catalog->setEnabled(values.schemaEnabled);
        m_mappings->setEnabled(values.schemaEnabled);
        m_hosts->setText(values.schemaHosts.join(QStringLiteral(", ")));
        m_hosts->setEnabled(values.schemaEnabled);
    }
    void store(AppSettingsValues &values) const override
    {
        values.schemaEnabled = m_enabled->isChecked();
        values.schemaCatalog = m_catalog->isChecked();
        values.schemaMappings.clear();
        for (const QString &line : m_mappings->toPlainText().split(QLatin1Char('\n'))) {
            const qsizetype equals = line.indexOf(QLatin1Char('='));
            const QString pattern = line.left(equals).trimmed();
            const QString schema = line.mid(equals + 1).trimmed();
            if (equals > 0 && !pattern.isEmpty() && !schema.isEmpty())
                values.schemaMappings << pattern + QLatin1Char('\t') + schema;
        }
        values.schemaHosts.clear();
        for (const QString &host : m_hosts->text().split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts))
            values.schemaHosts << host.trimmed().toLower();
    }

private:
    QCheckBox *m_enabled;
    QCheckBox *m_catalog;
    QPlainTextEdit *m_mappings;
    QLineEdit *m_hosts;
};

// Design > Colors: the color preview in the text and how the color picker starts.
class ColorsPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit ColorsPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_preview(checkBox(QStringLiteral("colorPreview"), tr("Show a swatch in front of color values (#FF8800, rgb(), hsl())"), this))
        , m_gutter(checkBox(QStringLiteral("gutterColors"),
                            tr("CSS, HTML and JavaScript: show the colors of a line next to its number (a click edits them)"), this))
        , m_alpha(checkBox(QStringLiteral("colorAlpha"), tr("Show the alpha channel (transparency) in the color picker"), this))
        , m_channel(new QComboBox(this))
    {
        m_channel->setObjectName(QStringLiteral("colorChannel"));
        const std::pair<const char *, const char *> channels[] = {
            {"h", QT_TR_NOOP("Hue (H)")},     {"s", QT_TR_NOOP("Saturation (S)")}, {"v", QT_TR_NOOP("Brightness (B)")},
            {"r", QT_TR_NOOP("Red (R)")},     {"g", QT_TR_NOOP("Green (G)")},      {"b", QT_TR_NOOP("Blue (B)")}};
        for (const auto &[key, text] : channels)
            m_channel->addItem(tr(text), QLatin1String(key));
        auto *picker = new QGroupBox(tr("Color picker"), this);
        auto *form = new QFormLayout(picker);
        form->addRow(tr("Bar shows:"), m_channel);
        form->addRow(m_alpha);
        form->addRow(note(tr("The field shows the other two channels, as in image editors. The picker is used for "
                             "the theme colors, by Tools > Pick Color and by plugins."),
                          picker));
        auto *preview = new ColorButton(QColor(0xFF, 0x88, 0x00), true, picker);
        preview->setObjectName(QStringLiteral("colorPickerTry"));
        preview->setToolTip(tr("Try the color picker"));
        form->addRow(tr("Try it:"), preview);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_preview);
        layout->addWidget(m_gutter);
        layout->addWidget(picker);
        layout->addStretch(1);
    }

    void load(const AppSettingsValues &values) override
    {
        m_preview->setChecked(values.editor.colorPreview);
        m_gutter->setChecked(values.editor.gutterColors);
        m_alpha->setChecked(values.colorAlpha);
        m_channel->setCurrentIndex(std::max(0, m_channel->findData(values.colorChannel)));
    }
    void store(AppSettingsValues &values) const override
    {
        values.editor.colorPreview = m_preview->isChecked();
        values.editor.gutterColors = m_gutter->isChecked();
        values.colorAlpha = m_alpha->isChecked();
        values.colorChannel = m_channel->currentData().toString();
    }

private:
    QCheckBox *m_preview;
    QCheckBox *m_gutter;
    QCheckBox *m_alpha;
    QComboBox *m_channel;
};

// Formatting > Log Files: where an entry of a log starts, per file pattern.
class LogFilesPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit LogFilesPage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_rules(new QPlainTextEdit(this))
        , m_variable(new QPlainTextEdit(this))
        , m_problem(new QLabel(this))
    {
        m_rules->setObjectName(QStringLiteral("logEntryRules"));
        m_rules->setPlaceholderText(QStringLiteral("*.log = \\d{4}-\\d{2}-\\d{2}\n**/myapp/*.txt = \\[\\w+\\]"));
        m_problem->setObjectName(QStringLiteral("logEntryRulesProblem"));
        m_problem->setWordWrap(true);
        m_problem->setStyleSheet(QStringLiteral("color: #C62828"));
        m_problem->hide();
        auto *rules = new QGroupBox(tr("Where an entry starts"), this);
        auto *rulesLayout = new QVBoxLayout(rules);
        rulesLayout->addWidget(note(tr("Lines after the first line of an entry belong to it, e.g. stack traces: the log "
                                       "filter and the statistics show and count them with their entry. Automatically, "
                                       "an entry starts with a time stamp when the file starts with one and many lines do; otherwise "
                                       "indented lines, \"Caused by:\" and Python tracebacks belong to the entry before."),
                                    rules));
        rulesLayout->addWidget(m_rules, 1);
        rulesLayout->addWidget(note(tr("Own rules, one per line: file pattern = regular expression. A line where the "
                                       "expression matches at its start begins a new entry; the first matching pattern "
                                       "counts. Files without a rule are handled automatically."),
                                    rules));
        rulesLayout->addWidget(m_problem);
        m_variable->setObjectName(QStringLiteral("logVariableParts"));
        m_variable->setPlaceholderText(QStringLiteral("user=\\w+\nsession [A-Za-z0-9]+"));
        auto *variable = new QGroupBox(tr("Variable parts (statistics)"), this);
        auto *variableLayout = new QVBoxLayout(variable);
        variableLayout->addWidget(note(tr("The statistics group entries that differ only in variable parts. Always "
                                          "variable: the time stamp, numbers, IDs and GUIDs, IP and hex addresses; "
                                          "words that differ between otherwise equal entries become <*>."),
                                       variable));
        variableLayout->addWidget(m_variable, 1);
        variableLayout->addWidget(note(tr("Further variable parts, one regular expression per line: what it matches "
                                          "counts as <*>."),
                                       variable));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(rules, 1);
        layout->addWidget(variable, 1);
        connect(m_rules, &QPlainTextEdit::textChanged, this, &LogFilesPage::check);
        connect(m_variable, &QPlainTextEdit::textChanged, this, &LogFilesPage::check);
    }

    void load(const AppSettingsValues &values) override
    {
        QStringList lines;
        for (const QString &rule : values.logEntryRules)
            lines << rule.section(QLatin1Char('\t'), 0, 0) + QStringLiteral(" = ") + rule.section(QLatin1Char('\t'), 1);
        m_rules->setPlainText(lines.join(QLatin1Char('\n')));
        m_variable->setPlainText(values.logVariableParts.join(QLatin1Char('\n')));
    }
    void store(AppSettingsValues &values) const override
    {
        values.logEntryRules.clear();
        for (const auto &[pattern, expression] : rules())
            values.logEntryRules << pattern + QLatin1Char('\t') + expression;
        values.logVariableParts = variableParts();
    }

private:
    std::vector<std::pair<QString, QString>> rules() const
    {
        std::vector<std::pair<QString, QString>> out;
        for (const QString &line : m_rules->toPlainText().split(QLatin1Char('\n'))) {
            const qsizetype equals = line.indexOf(QLatin1Char('='));
            const QString pattern = line.left(equals).trimmed();
            const QString expression = line.mid(equals + 1).trimmed();
            if (equals > 0 && !pattern.isEmpty() && !expression.isEmpty())
                out.emplace_back(pattern, expression);
        }
        return out;
    }
    QStringList variableParts() const
    {
        QStringList out;
        for (const QString &line : m_variable->toPlainText().split(QLatin1Char('\n')))
            if (!line.trimmed().isEmpty())
                out << line.trimmed();
        return out;
    }
    void check()
    {
        QStringList problems;
        for (const auto &[pattern, expression] : rules()) {
            const QRegularExpression regex(expression);
            if (!regex.isValid())
                problems << tr("%1: %2 (the rule is not used)").arg(pattern, regex.errorString());
        }
        for (const QString &part : variableParts()) {
            const QRegularExpression regex(part);
            if (!regex.isValid())
                problems << tr("%1: %2 (the rule is not used)").arg(part, regex.errorString());
        }
        m_problem->setText(problems.join(QLatin1Char('\n')));
        m_problem->setVisible(!problems.isEmpty());
    }

    QPlainTextEdit *m_rules;
    QPlainTextEdit *m_variable;
    QLabel *m_problem;
};

// Preferences > Network: online or offline mode. An administrator can fix it
// (wplus-defaults.ini); the page then only shows it.
class NetworkPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit NetworkPage(bool locked, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_online(new QRadioButton(tr("Online"), this))
        , m_offline(new QRadioButton(tr("Offline mode"), this))
    {
        m_online->setObjectName(QStringLiteral("networkOnline"));
        m_offline->setObjectName(QStringLiteral("networkOffline"));
        auto *mode = new QGroupBox(tr("Internet access"), this);
        mode->setObjectName(QStringLiteral("networkMode"));
        auto *modeLayout = new QVBoxLayout(mode);
        modeLayout->addWidget(m_online);
        modeLayout->addWidget(note(tr("w+ connects to the Internet only when you ask for it, e.g. to download a "
                                      "spelling dictionary."),
                                   mode));
        modeLayout->addWidget(m_offline);
        modeLayout->addWidget(note(tr("For computers without Internet access: w+ never connects to the Internet by "
                                      "itself. Dictionaries are not downloaded (German and English come with w+, more "
                                      "can be copied into the dictionary folders) and \"Search on the Internet\" is "
                                      "hidden."),
                                   mode));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(mode);
        if (locked) {
            mode->setEnabled(false);
            QLabel *byAdmin = note(tr("Set by the administrator (wplus-defaults.ini next to the program)."), this);
            byAdmin->setObjectName(QStringLiteral("networkLocked"));
            layout->addWidget(byAdmin);
        }
        layout->addWidget(note(tr("API requests are not affected: they go to the addresses you enter, also to servers "
                                  "in the local network."),
                               this));
        layout->addStretch();
        connect(m_offline, &QRadioButton::toggled, this, &NetworkPage::offlineChanged);
    }

    void load(const AppSettingsValues &values) override { (values.offline ? m_offline : m_online)->setChecked(true); }
    void store(AppSettingsValues &values) const override { values.offline = m_offline->isChecked(); }

signals:
    void offlineChanged(bool offline);

private:
    QRadioButton *m_online;
    QRadioButton *m_offline;
};


// Appearance > Themes: the theme in use (ticked), the colors of each theme, own
// themes as copies of another one, import and export, and a preview.
class ThemesPage : public PreferencesPage
{
    Q_OBJECT

public:
    ThemesPage(const QString &dataDirectory, FormatRegistry *formats, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_dataDirectory(dataDirectory)
        , m_list(new QListWidget(this))
        , m_colors(new QTreeWidget(this))
        , m_name(new QLineEdit(this))
        , m_base(new QLabel(this))
        , m_previewDocument(new Document)
        , m_preview(new EditorView(m_previewDocument, this))
    {
        m_list->setObjectName(QStringLiteral("themeList"));
        m_colors->setObjectName(QStringLiteral("themeColors"));
        m_colors->setHeaderLabels({tr("Color"), tr("Value")});
        m_colors->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_colors->header()->setStretchLastSection(false);
        m_colors->header()->resizeSection(1, 120);
        m_name->setObjectName(QStringLiteral("themeName"));
        auto *add = new QPushButton(tr("&New"), this);
        add->setObjectName(QStringLiteral("themeNew"));
        add->setToolTip(tr("A new theme as a copy of the selected one"));
        m_delete = new QPushButton(tr("&Delete"), this);
        m_delete->setObjectName(QStringLiteral("themeDelete"));
        auto *importButton = new QPushButton(tr("&Import..."), this);
        auto *exportButton = new QPushButton(tr("E&xport..."), this);
        m_choose = new QPushButton(tr("&Choose Color..."), this);
        m_choose->setObjectName(QStringLiteral("themeChooseColor"));

        // The preview: JSON in the theme's colors.
        m_previewDocument->setParent(m_preview); // goes with the view, never before it
        m_previewDocument->insert(0, "{\n  \"name\": \"w+\",\n  \"fast\": true,\n  \"version\": 1.5,\n"
                                    "  \"formats\": [\"json\", \"yaml\", null] // a comment\n}\n");
        m_previewDocument->setWriteProtected(true);
        EditorSettings settings;
        settings.showMinimap = false;
        m_preview->setSettings(settings);
        if (formats) {
            if (FormatPlugin *json = formats->formatFor(QStringLiteral("preview.json"), {}))
                m_preview->setFormat(json);
        }
        m_preview->setFixedHeight(130);
        m_preview->setObjectName(QStringLiteral("themePreview"));

        auto *buttons = new QHBoxLayout;
        buttons->addWidget(add);
        buttons->addWidget(m_delete);
        buttons->addStretch();
        buttons->addWidget(importButton);
        buttons->addWidget(exportButton);
        auto *left = new QVBoxLayout;
        left->addWidget(m_list, 1);
        left->addLayout(buttons);
        auto *nameForm = new QFormLayout;
        nameForm->addRow(tr("Name:"), m_name);
        nameForm->addRow(tr("Based on:"), m_base);
        auto *right = new QVBoxLayout;
        right->addLayout(nameForm);
        right->addWidget(m_colors, 1);
        auto *chooseRow = new QHBoxLayout;
        chooseRow->addWidget(m_choose);
        chooseRow->addStretch();
        right->addLayout(chooseRow);
        auto *top = new QHBoxLayout;
        top->addLayout(left, 2);
        top->addLayout(right, 3);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addLayout(top, 1);
        layout->addWidget(note(tr("The ticked theme is used. Built-in themes cannot be changed: make a copy with New. "
                                  "A color is changed by double-clicking its value or with Choose Color."),
                               this));
        layout->addWidget(m_preview);

        connect(m_list, &QListWidget::currentRowChanged, this, &ThemesPage::showColors);
        connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
            if (item->checkState() != Qt::Checked)
                return;
            const QSignalBlocker block(m_list);
            for (int i = 0; i < m_list->count(); ++i) { // one theme is in use
                if (m_list->item(i) != item)
                    m_list->item(i)->setCheckState(Qt::Unchecked);
            }
        });
        connect(add, &QPushButton::clicked, this, &ThemesPage::addTheme);
        connect(m_delete, &QPushButton::clicked, this, [this] {
            const int row = m_list->currentRow();
            if (row < 0 || m_entries[size_t(row)].builtIn)
                return;
            if (!m_entries[size_t(row)].id.startsWith(QLatin1String("new:")))
                m_deleted << m_entries[size_t(row)].id;
            const bool wasUsed = m_list->item(row)->checkState() == Qt::Checked;
            m_entries.erase(m_entries.begin() + row);
            delete m_list->takeItem(row);
            if (wasUsed && m_list->count() > 0)
                m_list->item(0)->setCheckState(Qt::Checked);
        });
        connect(m_name, &QLineEdit::textEdited, this, [this](const QString &text) {
            const int row = m_list->currentRow();
            if (row < 0 || m_entries[size_t(row)].builtIn)
                return;
            m_entries[size_t(row)].name = text;
            m_entries[size_t(row)].modified = true;
            m_list->item(row)->setText(text);
        });
        connect(m_colors, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
            const int row = m_list->currentRow();
            const QString key = item->data(0, Qt::UserRole).toString();
            if (column != 1 || row < 0 || key.isEmpty() || m_entries[size_t(row)].builtIn)
                return;
            const QColor color = QColor::fromString(item->text(1).trimmed());
            if (!color.isValid())
                return;
            m_entries[size_t(row)].colors.setColor(key, color);
            m_entries[size_t(row)].modified = true;
            const QSignalBlocker block(m_colors); // the new swatch would report a change again
            showSwatch(item, color);
            m_preview->setTheme(m_entries[size_t(row)].colors);
        });
        connect(m_colors, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int column) {
            if (column == 0)
                chooseColor(item);
        });
        connect(m_choose, &QPushButton::clicked, this, [this] { chooseColor(m_colors->currentItem()); });
        connect(importButton, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getOpenFileName(this, tr("Import Theme"), {}, tr("Themes (*.json)"));
            if (file.isEmpty())
                return;
            const QString id = Themes::import(m_dataDirectory, file);
            if (id.isEmpty()) {
                QMessageBox::warning(this, tr("Import Theme"), tr("%1 is not a w+ theme.").arg(QDir::toNativeSeparators(file)));
                return;
            }
            appendEntry(Themes::load(m_dataDirectory, id, false), id, false);
            m_list->setCurrentRow(m_list->count() - 1);
        });
        connect(exportButton, &QPushButton::clicked, this, [this] {
            const int row = m_list->currentRow();
            if (row < 0)
                return;
            const Entry &entry = m_entries[size_t(row)];
            const QString file = QFileDialog::getSaveFileName(this, tr("Export Theme"), entry.name + QStringLiteral(".json"),
                                                              tr("Themes (*.json)"));
            if (file.isEmpty())
                return;
            QJsonObject json{{QStringLiteral("name"), entry.name},
                             {QStringLiteral("base"), entry.base},
                             {QStringLiteral("colors"), entry.colors.toJson(entry.base == QLatin1String("dark") ? EditorTheme::dark()
                                                                                                               : EditorTheme::light())}};
            QSaveFile out(file);
            if (out.open(QIODevice::WriteOnly)) {
                out.write(QJsonDocument(json).toJson());
                out.commit();
            }
        });
    }

    void load(const AppSettingsValues &values) override
    {
        const QSignalBlocker block(m_list);
        m_list->clear();
        m_entries.clear();
        m_deleted.clear();
        const bool systemDark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        for (const Themes::Info &info : Themes::available(m_dataDirectory))
            appendEntry(Themes::load(m_dataDirectory, info.id, systemDark), info.id, info.builtIn, info.name);
        int used = 0;
        for (size_t i = 0; i < m_entries.size(); ++i) {
            if (m_entries[i].id == values.theme)
                used = int(i);
        }
        m_list->item(used)->setCheckState(Qt::Checked);
        m_list->setCurrentRow(used);
        showColors(used);
    }

    void store(AppSettingsValues &values) const override
    {
        for (const QString &id : m_deleted)
            Themes::remove(m_dataDirectory, id);
        m_deleted.clear();
        for (Entry &entry : m_entries) {
            if (entry.builtIn || !entry.modified)
                continue;
            const QString id = Themes::save(m_dataDirectory, entry.id.startsWith(QLatin1String("new:")) ? QString() : entry.id,
                                            entry.name, entry.base, entry.colors);
            if (!id.isEmpty()) {
                entry.id = id;
                entry.modified = false;
            }
        }
        for (int i = 0; i < m_list->count(); ++i) {
            if (m_list->item(i)->checkState() == Qt::Checked && !m_entries[size_t(i)].id.startsWith(QLatin1String("new:")))
                values.theme = m_entries[size_t(i)].id;
        }
    }

private:
    struct Entry
    {
        QString id;
        QString name;
        QString base;
        EditorTheme colors;
        bool builtIn = false;
        bool modified = false;
    };

    static QString builtInName(const QString &id)
    {
        if (id == QLatin1String("system"))
            return tr("System (light or dark)");
        if (id == QLatin1String("dark"))
            return tr("Dark");
        return tr("Light");
    }

    void appendEntry(const Themes::Theme &theme, const QString &id, bool builtIn, const QString &name = {})
    {
        Entry entry{id, builtIn ? builtInName(id) : (theme.name.isEmpty() ? name : theme.name), theme.base, theme.colors, builtIn, false};
        auto *item = new QListWidgetItem(entry.name, m_list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        if (builtIn) {
            QFont font = item->font();
            font.setItalic(true);
            item->setFont(font);
        }
        m_entries.push_back(entry);
    }

    void addTheme()
    {
        const int row = std::max(0, m_list->currentRow());
        Entry copy = m_entries[size_t(row)];
        copy.builtIn = false;
        copy.modified = true;
        copy.id = QStringLiteral("new:%1").arg(++m_newCount);
        copy.name = tr("My Theme %1").arg(m_newCount);
        auto *item = new QListWidgetItem(copy.name, m_list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        m_entries.push_back(copy);
        m_list->setCurrentRow(m_list->count() - 1);
        m_name->setFocus();
        m_name->selectAll();
    }

    static void showSwatch(QTreeWidgetItem *item, const QColor &color)
    {
        QPixmap swatch(14, 14);
        swatch.fill(color);
        item->setIcon(1, QIcon(swatch));
    }

    void chooseColor(QTreeWidgetItem *item)
    {
        const int row = m_list->currentRow();
        if (!item || row < 0 || m_entries[size_t(row)].builtIn || item->data(0, Qt::UserRole).toString().isEmpty())
            return;
        const auto color = ColorDialog::getColor(QColor::fromString(item->text(1)), this, item->text(0), true);
        if (color)
            item->setText(1, ColorButton::colorName(*color));
    }

    // The colors of the theme in groups, read-only for built-in themes.
    void showColors(int row)
    {
        const QSignalBlocker block(m_colors);
        m_colors->clear();
        if (row < 0 || row >= int(m_entries.size()))
            return;
        const Entry &entry = m_entries[size_t(row)];
        m_name->setText(entry.name);
        m_name->setEnabled(!entry.builtIn);
        m_base->setText(entry.base == QLatin1String("dark") ? tr("Dark") : tr("Light"));
        m_delete->setEnabled(!entry.builtIn);
        m_choose->setEnabled(!entry.builtIn);
        QTreeWidgetItem *group = nullptr;
        QString groupName;
        entry.colors.forEachColor([&](const QString &key, const QColor &color) {
            const auto [label, groupLabel] = labelOf(key);
            if (groupLabel != groupName) {
                groupName = groupLabel;
                group = new QTreeWidgetItem(m_colors, {groupLabel});
                group->setFirstColumnSpanned(true);
                group->setExpanded(true);
            }
            auto *item = new QTreeWidgetItem(group, {label, color.alpha() == 255 ? color.name().toUpper() : color.name(QColor::HexArgb).toUpper()});
            item->setData(0, Qt::UserRole, key);
            item->setToolTip(0, key);
            showSwatch(item, color);
            if (!entry.builtIn)
                item->setFlags(item->flags() | Qt::ItemIsEditable);
        });
        m_preview->setTheme(entry.colors);
    }

    // The name of a color and its group, in the UI language.
    static std::pair<QString, QString> labelOf(const QString &key)
    {
        static const std::vector<std::tuple<const char *, const char *, const char *>> names{
            {"background", QT_TR_NOOP("Background"), QT_TR_NOOP("Editor")},
            {"text", QT_TR_NOOP("Text"), QT_TR_NOOP("Editor")},
            {"gutterBackground", QT_TR_NOOP("Line number area"), QT_TR_NOOP("Editor")},
            {"lineNumber", QT_TR_NOOP("Line numbers"), QT_TR_NOOP("Editor")},
            {"currentLineNumber", QT_TR_NOOP("Number of the current line"), QT_TR_NOOP("Editor")},
            {"currentLine", QT_TR_NOOP("Current line"), QT_TR_NOOP("Editor")},
            {"selection", QT_TR_NOOP("Selection"), QT_TR_NOOP("Editor")},
            {"occurrence", QT_TR_NOOP("Same text as the selection"), QT_TR_NOOP("Editor")},
            {"caret", QT_TR_NOOP("Cursor"), QT_TR_NOOP("Editor")},
            {"pageGuide", QT_TR_NOOP("Page width line"), QT_TR_NOOP("Editor")},
            {"modifiedLine", QT_TR_NOOP("Change bar: not saved"), QT_TR_NOOP("Editor")},
            {"savedLine", QT_TR_NOOP("Change bar: saved"), QT_TR_NOOP("Editor")},
            {"versionAdded", QT_TR_NOOP("Change bar: added since the last commit"), QT_TR_NOOP("Editor")},
            {"versionModified", QT_TR_NOOP("Change bar: changed since the last commit"), QT_TR_NOOP("Editor")},
            {"versionDeleted", QT_TR_NOOP("Change bar: deleted since the last commit"), QT_TR_NOOP("Editor")},
            {"annotationRecent", QT_TR_NOOP("Blame column: newest changes"), QT_TR_NOOP("Editor")},
            {"whitespace", QT_TR_NOOP("Invisible characters"), QT_TR_NOOP("Editor")},
            {"controlBackground", QT_TR_NOOP("Control characters: background"), QT_TR_NOOP("Editor")},
            {"controlText", QT_TR_NOOP("Control characters: text"), QT_TR_NOOP("Editor")},
            {"key", QT_TR_NOOP("Keys"), QT_TR_NOOP("Syntax")},
            {"string", QT_TR_NOOP("Strings"), QT_TR_NOOP("Syntax")},
            {"number", QT_TR_NOOP("Numbers"), QT_TR_NOOP("Syntax")},
            {"boolean", QT_TR_NOOP("true / false"), QT_TR_NOOP("Syntax")},
            {"null", QT_TR_NOOP("null"), QT_TR_NOOP("Syntax")},
            {"punctuation", QT_TR_NOOP("Punctuation"), QT_TR_NOOP("Syntax")},
            {"comment", QT_TR_NOOP("Comments"), QT_TR_NOOP("Syntax")},
            {"section", QT_TR_NOOP("INI sections"), QT_TR_NOOP("Syntax")},
            {"tag", QT_TR_NOOP("XML/HTML tags"), QT_TR_NOOP("Syntax")},
            {"attribute", QT_TR_NOOP("XML/HTML attributes"), QT_TR_NOOP("Syntax")},
            {"invalid", QT_TR_NOOP("Invalid text"), QT_TR_NOOP("Syntax")},
            {"keyword", QT_TR_NOOP("Keywords"), QT_TR_NOOP("Syntax")},
            {"type", QT_TR_NOOP("Types"), QT_TR_NOOP("Syntax")},
            {"builtin", QT_TR_NOOP("Built-in commands"), QT_TR_NOOP("Syntax")},
            {"program", QT_TR_NOOP("Program calls"), QT_TR_NOOP("Syntax")},
            {"variable", QT_TR_NOOP("Variables"), QT_TR_NOOP("Syntax")},
            {"directive", QT_TR_NOOP("Directives"), QT_TR_NOOP("Syntax")},
            {"label", QT_TR_NOOP("Labels"), QT_TR_NOOP("Syntax")},
            {"operator", QT_TR_NOOP("Operators"), QT_TR_NOOP("Syntax")},
            {"logError", QT_TR_NOOP("Errors"), QT_TR_NOOP("Log files")},
            {"logWarning", QT_TR_NOOP("Warnings"), QT_TR_NOOP("Log files")},
            {"logInfo", QT_TR_NOOP("Information"), QT_TR_NOOP("Log files")},
            {"logDebug", QT_TR_NOOP("Debug"), QT_TR_NOOP("Log files")},
            {"logTrace", QT_TR_NOOP("Trace"), QT_TR_NOOP("Log files")},
            {"timestamp", QT_TR_NOOP("Time stamps"), QT_TR_NOOP("Log files")},
            {"logErrorLine", QT_TR_NOOP("Error lines: background"), QT_TR_NOOP("Log files")},
            {"logWarningLine", QT_TR_NOOP("Warning lines: background"), QT_TR_NOOP("Log files")},
            {"heading", QT_TR_NOOP("Headings"), QT_TR_NOOP("Markdown and links")},
            {"link", QT_TR_NOOP("Links"), QT_TR_NOOP("Markdown and links")},
            {"linkHover", QT_TR_NOOP("Link under the mouse"), QT_TR_NOOP("Markdown and links")},
            {"linkHoverBackground", QT_TR_NOOP("Link under the mouse: background"), QT_TR_NOOP("Markdown and links")},
            {"markup", QT_TR_NOOP("Markup (** # >)"), QT_TR_NOOP("Markdown and links")},
            {"quote", QT_TR_NOOP("Quotes"), QT_TR_NOOP("Markdown and links")},
            {"code", QT_TR_NOOP("Code"), QT_TR_NOOP("Markdown and links")},
            {"codeBackground", QT_TR_NOOP("Code: background"), QT_TR_NOOP("Markdown and links")},
            {"rule", QT_TR_NOOP("Rules"), QT_TR_NOOP("Markdown and links")},
            {"hexZero", QT_TR_NOOP("Bytes 00"), QT_TR_NOOP("Hex view")},
            {"hexControl", QT_TR_NOOP("Control bytes"), QT_TR_NOOP("Hex view")},
            {"hexHigh", QT_TR_NOOP("Bytes 80-FF"), QT_TR_NOOP("Hex view")},
            {"hexCaret", QT_TR_NOOP("Byte at the cursor"), QT_TR_NOOP("Hex view")},
            {"hexChanged", QT_TR_NOOP("Changed bytes"), QT_TR_NOOP("Hex view")},
            {"bracket", QT_TR_NOOP("Brackets"), QT_TR_NOOP("Brackets and folding")},
            {"blockBackground", QT_TR_NOOP("Block around the cursor"), QT_TR_NOOP("Brackets and folding")},
            {"blockBracket", QT_TR_NOOP("Brackets of that block"), QT_TR_NOOP("Brackets and folding")},
            {"foldMarker", QT_TR_NOOP("Fold markers"), QT_TR_NOOP("Brackets and folding")},
            {"foldPlaceholder", QT_TR_NOOP("Folded text: background"), QT_TR_NOOP("Brackets and folding")},
            {"foldPlaceholderText", QT_TR_NOOP("Folded text"), QT_TR_NOOP("Brackets and folding")},
            {"error", QT_TR_NOOP("Errors"), QT_TR_NOOP("Marks")},
            {"warning", QT_TR_NOOP("Warnings"), QT_TR_NOOP("Marks")},
            {"hint", QT_TR_NOOP("Hints"), QT_TR_NOOP("Marks")},
            {"spelling", QT_TR_NOOP("Spelling mistakes"), QT_TR_NOOP("Marks")},
            {"grammar", QT_TR_NOOP("Grammar mistakes"), QT_TR_NOOP("Marks")},
            {"hoverMark", QT_TR_NOOP("Lines a tooltip points at"), QT_TR_NOOP("Marks")},
            {"bookmark", QT_TR_NOOP("Bookmarks"), QT_TR_NOOP("Marks")},
            {"note", QT_TR_NOOP("Notes: stripe and frame"), QT_TR_NOOP("Notes")},
            {"noteBackground", QT_TR_NOOP("Noted text: background"), QT_TR_NOOP("Notes")},
            {"notesColumn", QT_TR_NOOP("Notes column"), QT_TR_NOOP("Notes")},
            {"noteBox", QT_TR_NOOP("Note: background"), QT_TR_NOOP("Notes")},
            {"diffChanged", QT_TR_NOOP("Changed lines"), QT_TR_NOOP("Compare")},
            {"diffChangedWord", QT_TR_NOOP("Changed words"), QT_TR_NOOP("Compare")},
            {"diffDeleted", QT_TR_NOOP("Lines only on the left"), QT_TR_NOOP("Compare")},
            {"diffInserted", QT_TR_NOOP("Lines only on the right"), QT_TR_NOOP("Compare")},
            {"diffFiller", QT_TR_NOOP("Filler rows"), QT_TR_NOOP("Compare")},
            {"diffFillerHatch", QT_TR_NOOP("Filler rows: hatching"), QT_TR_NOOP("Compare")},
            {"diffCurrent", QT_TR_NOOP("Current difference"), QT_TR_NOOP("Compare")},
        };
        for (const auto &[name, label, group] : names) {
            if (key == QLatin1String(name))
                return {tr(label), tr(group)};
        }
        // Numbered colors: "bracketDepth2", "highlight3", "binarySection1", "binaryField1".
        static const QRegularExpression numbered(QStringLiteral("^([A-Za-z]+?)(\\d+)$"));
        const QRegularExpressionMatch match = numbered.match(key);
        const QString stem = match.captured(1);
        const QString n = match.captured(2);
        if (stem == QLatin1String("bracketDepth"))
            return {tr("Brackets, depth %1").arg(n), tr("Brackets and folding")};
        if (stem == QLatin1String("highlight"))
            return {tr("Highlight color %1").arg(n), tr("Marks")};
        if (stem == QLatin1String("binarySection"))
            return {tr("Section %1").arg(n), tr("Binary files")};
        if (stem == QLatin1String("binaryField"))
            return {tr("Field %1 at the cursor").arg(n), tr("Binary files")};
        return {key, tr("Other")};
    }

    QString m_dataDirectory;
    QListWidget *m_list;
    QTreeWidget *m_colors;
    QLineEdit *m_name;
    QLabel *m_base;
    QPushButton *m_delete = nullptr;
    QPushButton *m_choose = nullptr;
    Document *m_previewDocument;
    EditorView *m_preview;
    mutable std::vector<Entry> m_entries;
    mutable QStringList m_deleted;
    int m_newCount = 0;
};

// Formatting > Document Types: settings of one document type that differ from the
// general ones. Each setting is "Like the general setting" or a value of its own.
class DocumentTypesPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit DocumentTypesPage(FormatRegistry *formats, QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_list(new QListWidget(this))
        , m_wrap(new QComboBox(this))
        , m_tabWidth(new QSpinBox(this))
        , m_tabInserts(new QComboBox(this))
        , m_pageWidth(new QSpinBox(this))
        , m_reset(new QPushButton(tr("&Reset This Type"), this))
    {
        m_list->setObjectName(QStringLiteral("documentTypes"));
        m_reset->setObjectName(QStringLiteral("resetDocumentType"));
        // Plain text, then the formats by name.
        std::vector<std::pair<QString, QString>> types;
        if (formats) {
            for (const FormatPlugin *format : formats->formats())
                types.emplace_back(format->formatName(), format->formatId());
        }
        std::sort(types.begin(), types.end(), [](const auto &a, const auto &b) {
            return QString::localeAwareCompare(a.first, b.first) < 0;
        });
        types.insert(types.begin(), {tr("Plain text"), QStringLiteral("text")});
        for (const auto &[name, id] : types) {
            auto *item = new QListWidgetItem(name, m_list);
            item->setData(Qt::UserRole, id);
        }
        const QString general = tr("Like the general setting");
        m_wrap->setObjectName(QStringLiteral("typeWrapMode"));
        m_wrap->addItem(general, QString());
        m_wrap->addItem(tr("Off"), QStringLiteral("off"));
        m_wrap->addItem(tr("At the window width"), QStringLiteral("window"));
        m_wrap->addItem(tr("At the page width"), QStringLiteral("page"));
        m_tabWidth->setObjectName(QStringLiteral("typeTabWidth"));
        m_tabWidth->setRange(AppSettings::kMinTabWidth - 1, AppSettings::kMaxTabWidth);
        m_tabWidth->setSpecialValueText(general); // the lowest value: no value of its own
        m_tabInserts->setObjectName(QStringLiteral("typeTabInserts"));
        m_tabInserts->addItem(general, QString());
        m_tabInserts->addItem(tr("A tab character"), QStringLiteral("tab"));
        m_tabInserts->addItem(tr("The document's indentation"), QStringLiteral("document"));
        m_tabInserts->addItem(tr("Spaces up to the next tab stop"), QStringLiteral("spaces"));
        m_pageWidth->setObjectName(QStringLiteral("typePageWidth"));
        m_pageWidth->setRange(AppSettings::kMinPageWidth - 1, AppSettings::kMaxPageWidth);
        m_pageWidth->setSpecialValueText(general);
        m_pageWidth->setSuffix(tr(" columns"));

        auto *form = new QFormLayout;
        form->addRow(tr("Word wrap:"), m_wrap);
        form->addRow(tr("Tab width:"), m_tabWidth);
        form->addRow(tr("The Tab key inserts:"), m_tabInserts);
        form->addRow(tr("Page width:"), m_pageWidth);
        const std::pair<const char *, QString> switches[] = {
            {"autoFormat", tr("Format automatically:")},
            {"autoSign", tr("Auto-Sign:")},
            {"autoCompletion", tr("Suggestions while typing:")},
            {"showWhitespace", tr("Show spaces and tabs:")},
        };
        const auto addSwitch = [&](QFormLayout *to, const char *key, const QString &label) {
            auto *box = new QComboBox(this);
            box->setObjectName(QStringLiteral("type_") + QLatin1String(key));
            box->addItem(general, QVariant());
            box->addItem(tr("On"), true);
            box->addItem(tr("Off"), false);
            to->addRow(label, box);
            m_switches.emplace_back(QString::fromLatin1(key), box);
            return box;
        };
        for (const auto &[key, label] : switches)
            addSwitch(form, key, label);
        // The editor behavior: one line each, the text as the tooltip.
        auto *behavior = new QGroupBox(tr("Editor behavior"), this);
        auto *behaviorForm = new QFormLayout(behavior);
        for (const AppSettings::BehaviorSwitch &entry : AppSettings::behaviorSwitches()) {
            const BehaviorText text = behaviorText(entry.key);
            addSwitch(behaviorForm, entry.key, text.label)->setToolTip(text.text);
        }
        form->addRow(behavior);
        form->addRow(QString(), m_reset);
        form->addRow(note(tr("A .editorconfig file of the document's folder still decides the indentation and tab width. "
                             "The View menu changes a type's own setting while a document of that type is shown."),
                          this));

        auto *layout = new QHBoxLayout(this);
        layout->addWidget(m_list, 1);
        layout->addLayout(form, 2);
        connect(m_list, &QListWidget::currentRowChanged, this, [this] { showType(); });
        connect(m_reset, &QPushButton::clicked, this, [this] {
            m_changes.remove(m_shown);
            showType();
        });
        for (QComboBox *box : std::initializer_list<QComboBox *>{m_wrap, m_tabInserts})
            connect(box, &QComboBox::currentIndexChanged, this, [this] { keep(); });
        for (QSpinBox *spin : {m_tabWidth, m_pageWidth})
            connect(spin, &QSpinBox::valueChanged, this, [this] { keep(); });
        for (const auto &[key, box] : m_switches)
            connect(box, &QComboBox::currentIndexChanged, this, [this] { keep(); });
    }

    void load(const AppSettingsValues &values) override
    {
        m_changes = values.documentTypes;
        m_list->setCurrentRow(0);
        showType();
        markTypes();
    }
    void store(AppSettingsValues &values) const override
    {
        QMap<QString, QVariantMap> types;
        for (auto it = m_changes.cbegin(); it != m_changes.cend(); ++it) {
            if (!it.value().isEmpty())
                types.insert(it.key(), it.value());
        }
        values.documentTypes = types;
    }

private:
    // The editors show the current type's settings.
    void showType()
    {
        const QListWidgetItem *item = m_list->currentItem();
        m_shown = item ? item->data(Qt::UserRole).toString() : QString();
        const QVariantMap changes = m_changes.value(m_shown);
        m_showing = true;
        m_wrap->setCurrentIndex(std::max(0, m_wrap->findData(changes.value(QStringLiteral("wrapMode")).toString())));
        m_tabWidth->setValue(changes.contains(QStringLiteral("tabWidth")) ? changes.value(QStringLiteral("tabWidth")).toInt()
                                                                         : m_tabWidth->minimum());
        m_tabInserts->setCurrentIndex(std::max(0, m_tabInserts->findData(changes.value(QStringLiteral("tabInserts")).toString())));
        m_pageWidth->setValue(changes.contains(QStringLiteral("pageWidthColumns"))
                                  ? changes.value(QStringLiteral("pageWidthColumns")).toInt()
                                  : m_pageWidth->minimum());
        for (const auto &[key, box] : m_switches)
            box->setCurrentIndex(!changes.contains(key) ? 0 : changes.value(key).toBool() ? 1 : 2);
        m_showing = false;
        markTypes();
    }
    // The editors changed: the shown type's settings follow.
    void keep()
    {
        if (m_showing || m_shown.isEmpty())
            return;
        QVariantMap changes;
        if (const QString wrap = m_wrap->currentData().toString(); !wrap.isEmpty())
            changes.insert(QStringLiteral("wrapMode"), wrap);
        if (m_tabWidth->value() != m_tabWidth->minimum())
            changes.insert(QStringLiteral("tabWidth"), m_tabWidth->value());
        if (const QString tab = m_tabInserts->currentData().toString(); !tab.isEmpty())
            changes.insert(QStringLiteral("tabInserts"), tab);
        if (m_pageWidth->value() != m_pageWidth->minimum())
            changes.insert(QStringLiteral("pageWidthColumns"), m_pageWidth->value());
        for (const auto &[key, box] : m_switches) {
            if (box->currentIndex() > 0)
                changes.insert(key, box->currentData().toBool());
        }
        if (changes.isEmpty())
            m_changes.remove(m_shown);
        else
            m_changes.insert(m_shown, changes);
        markTypes();
    }
    // Types with settings of their own are bold.
    void markTypes()
    {
        for (int row = 0; row < m_list->count(); ++row) {
            QListWidgetItem *item = m_list->item(row);
            QFont font = item->font();
            font.setBold(!m_changes.value(item->data(Qt::UserRole).toString()).isEmpty());
            item->setFont(font);
        }
        m_reset->setEnabled(!m_changes.value(m_shown).isEmpty());
    }

    QListWidget *m_list;
    QComboBox *m_wrap;
    QSpinBox *m_tabWidth;
    QComboBox *m_tabInserts;
    QSpinBox *m_pageWidth;
    QPushButton *m_reset;
    std::vector<std::pair<QString, QComboBox *>> m_switches;
    QMap<QString, QVariantMap> m_changes;
    QString m_shown;
    bool m_showing = false;
};

// Performance: the large-file mode and opening large files read-only.
class PerformancePage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit PerformancePage(QWidget *parent = nullptr)
        : PreferencesPage(parent)
        , m_limit(new QSpinBox(this))
        , m_noStructure(checkBox(QStringLiteral("largeFileNoStructure"),
                                 tr("Structure: folding, outline, block highlighting, path in the status bar"), this))
        , m_noSpelling(checkBox(QStringLiteral("largeFileNoSpelling"), tr("Spelling and grammar"), this))
        , m_noMinimapText(checkBox(QStringLiteral("largeFileNoMinimapText"), tr("Text in the minimap (marks stay)"), this))
        , m_noOccurrences(checkBox(QStringLiteral("largeFileNoOccurrences"),
                                   tr("Counting the selected text in the whole document"), this))
        , m_readOnlyLarge(checkBox(QStringLiteral("readOnlyLargeFiles"), tr("Open large files read-only"), this))
        , m_readOnlyLimit(new QSpinBox(this))
    {
        m_limit->setObjectName(QStringLiteral("largeFileLimitMb"));
        m_limit->setRange(0, AppSettings::kMaxLargeFileLimitMb);
        m_limit->setSuffix(tr(" MB"));
        m_limit->setSpecialValueText(tr("Never"));
        m_readOnlyLimit->setObjectName(QStringLiteral("readOnlyLimitMb"));
        m_readOnlyLimit->setRange(AppSettings::kMinReadOnlyLimitMb, AppSettings::kMaxReadOnlyLimitMb);
        m_readOnlyLimit->setSuffix(tr(" MB"));
        connect(m_readOnlyLarge, &QCheckBox::toggled, m_readOnlyLimit, &QWidget::setEnabled);
        connect(m_limit, &QSpinBox::valueChanged, this, [this](int mb) {
            for (QCheckBox *box : {m_noStructure, m_noSpelling, m_noMinimapText, m_noOccurrences})
                box->setEnabled(mb > 0);
        });

        auto *large = new QGroupBox(tr("Large-file mode"), this);
        auto *largeLayout = new QVBoxLayout(large);
        auto *limitRow = new QFormLayout;
        limitRow->addRow(tr("For documents larger than:"), m_limit);
        largeLayout->addLayout(limitRow);
        largeLayout->addWidget(new QLabel(tr("Turned off in them:"), large));
        for (QCheckBox *box : {m_noStructure, m_noSpelling, m_noMinimapText, m_noOccurrences})
            largeLayout->addWidget(box);
        largeLayout->addWidget(note(tr("Highlighting, search and editing always work. Structure can be analyzed up "
                                       "to 256 MB at most: the analysis needs the whole text in memory."),
                                    large));

        auto *protection = new QGroupBox(tr("Read-only"), this);
        auto *protectionLayout = new QVBoxLayout(protection);
        protectionLayout->addWidget(m_readOnlyLarge);
        auto *readOnlyRow = new QFormLayout;
        readOnlyRow->addRow(tr("Large means more than:"), m_readOnlyLimit);
        protectionLayout->addLayout(readOnlyRow);
        protectionLayout->addWidget(note(tr("Saving rewrites the whole file; the bar above such a document says how "
                                            "much free space that needs. \"Allow Editing\" lifts the protection."),
                                         protection));

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(large);
        layout->addWidget(protection);
        layout->addStretch();
    }
    void load(const AppSettingsValues &values) override
    {
        const LargeFileMode &large = values.editor.largeFile;
        m_limit->setValue(int(large.limitBytes / (1024 * 1024)));
        m_noStructure->setChecked(large.noStructure);
        m_noSpelling->setChecked(large.noSpelling);
        m_noMinimapText->setChecked(large.noMinimapText);
        m_noOccurrences->setChecked(large.noOccurrences);
        for (QCheckBox *box : {m_noStructure, m_noSpelling, m_noMinimapText, m_noOccurrences})
            box->setEnabled(large.limitBytes > 0);
        m_readOnlyLarge->setChecked(values.readOnlyLargeFiles);
        m_readOnlyLimit->setValue(values.readOnlyLimitMb);
        m_readOnlyLimit->setEnabled(values.readOnlyLargeFiles);
    }
    void store(AppSettingsValues &values) const override
    {
        LargeFileMode &large = values.editor.largeFile;
        large.limitBytes = qint64(m_limit->value()) * 1024 * 1024;
        large.noStructure = m_noStructure->isChecked();
        large.noSpelling = m_noSpelling->isChecked();
        large.noMinimapText = m_noMinimapText->isChecked();
        large.noOccurrences = m_noOccurrences->isChecked();
        values.readOnlyLargeFiles = m_readOnlyLarge->isChecked();
        values.readOnlyLimitMb = m_readOnlyLimit->value();
    }

private:
    QSpinBox *m_limit;
    QCheckBox *m_noStructure;
    QCheckBox *m_noSpelling;
    QCheckBox *m_noMinimapText;
    QCheckBox *m_noOccurrences;
    QCheckBox *m_readOnlyLarge;
    QSpinBox *m_readOnlyLimit;
};

} // namespace

void addDefaultPreferencesPages(PreferencesDialog &dialog, PluginManager *plugins, const QMenuBar *menus)
{
    dialog.addPage({PreferencesDialog::tr("General")}, new GeneralPage);
    // Profiles and restore points: act at once, so they keep the dialog's pages in step.
    auto *profiles = new SettingsProfilesPage(dialog.settings());
    profiles->setBeforeSaving([&dialog] { dialog.apply(); });
    profiles->setAfterReplacing([&dialog] { dialog.reload(); });
    dialog.addPage({PreferencesDialog::tr("Profiles")}, profiles);
    dialog.addPage({PreferencesDialog::tr("New Documents")}, new NewDocumentsPage);
    dialog.addPage({PreferencesDialog::tr("Session")}, new SessionPage);
    dialog.addPage({PreferencesDialog::tr("File Associations")}, new FileAssociationsPage);
    dialog.addPage({PreferencesDialog::tr("Toolbar")}, new ToolbarPage);
    ShortcutsPage *shortcuts = menus ? new ShortcutsPage(menus) : nullptr;
    if (shortcuts)
        dialog.addPage({PreferencesDialog::tr("Keyboard Shortcuts")}, shortcuts);
    dialog.addPage({PreferencesDialog::tr("Appearance")}, new AppearancePage);
    {
        // The preview highlights with the window's JSON format, if there is a window.
        const auto *window = menus ? qobject_cast<const MainWindow *>(menus->window()) : nullptr;
        dialog.addPage({PreferencesDialog::tr("Appearance"), PreferencesDialog::tr("Themes")},
                       new ThemesPage(dialog.settings()->dataDirectory(), window ? window->formats() : nullptr));
    }
    if (plugins) {
        dialog.addPage({PreferencesDialog::tr("Plugins")},
                       new PluginsPage(plugins, plugins->plugins(),
                                       PluginManager::userDirectory(dialog.settings()->dataDirectory())));
        for (Plugin *plugin : plugins->activePlugins()) {
            PluginSettingsPage *page = plugin->createSettingsPage(nullptr);
            if (!page)
                continue;
            auto *adapter = new PluginSettingsAdapter(page);
            dialog.addPage({PreferencesDialog::tr("Plugins"), plugin->name()}, adapter);
            if (shortcuts) { // the plugin's key fields show the same shortcuts
                for (ShortcutEdit *edit : adapter->findChildren<ShortcutEdit *>())
                    shortcuts->tie(edit);
            }
        }
    } else {
        dialog.addPage({PreferencesDialog::tr("Plugins")},
                       new PlaceholderPage(PreferencesDialog::tr("Plugins for more file types will be listed here.")));
    }
    dialog.addPage({PreferencesDialog::tr("Formatting")}, new FormattingPage);
    dialog.addPage({PreferencesDialog::tr("Formatting"), PreferencesDialog::tr("Editor Behavior")}, new EditorBehaviorPage);
    {
        const auto *window = menus ? qobject_cast<const MainWindow *>(menus->window()) : nullptr;
        dialog.addPage({PreferencesDialog::tr("Formatting"), PreferencesDialog::tr("Document Types")},
                       new DocumentTypesPage(window ? window->formats() : nullptr));
    }
    dialog.addPage({PreferencesDialog::tr("Formatting"), PreferencesDialog::tr("Schemas")},
                   new SchemaPage(dialog.settings()->dataDirectory()));
    dialog.addPage({PreferencesDialog::tr("Formatting"), PreferencesDialog::tr("Log Files")}, new LogFilesPage);
    dialog.addPage({PreferencesDialog::tr("Appearance"), PreferencesDialog::tr("Colors")}, new ColorsPage);
    dialog.addPage({PreferencesDialog::tr("View")}, new ViewPage);
    dialog.addPage({PreferencesDialog::tr("View"), PreferencesDialog::tr("Text Editor")}, new TextEditorPage);
    dialog.addPage({PreferencesDialog::tr("View"), PreferencesDialog::tr("Hex View")}, new HexPage);
    dialog.addPage({PreferencesDialog::tr("View"), PreferencesDialog::tr("Graphic View")}, new GraphicPage);
    dialog.addPage({PreferencesDialog::tr("Search")}, new SearchPage);
    dialog.addPage({PreferencesDialog::tr("Projects")}, new ProjectsPage);
    dialog.addPage({PreferencesDialog::tr("Notes and Markers")}, new NotesPage);
    dialog.addPage({PreferencesDialog::tr("Git")}, new GitPage);
    auto *spelling = new SpellingPage(dialog.settings()->dataDirectory());
    dialog.addPage({PreferencesDialog::tr("Spelling")}, spelling);
    dialog.addPage({PreferencesDialog::tr("Print")}, new PrintPage);
    dialog.addPage({PreferencesDialog::tr("API")}, new ApiPage);
    auto *network = new NetworkPage(dialog.settings()->isNetworkLocked());
    dialog.addPage({PreferencesDialog::tr("Network")}, network);
    QObject::connect(network, &NetworkPage::offlineChanged, spelling, &SpellingPage::setOffline);
    dialog.addPage({PreferencesDialog::tr("Performance")}, new PerformancePage);
    dialog.showPage({PreferencesDialog::tr("General")});
}

} // namespace wplus

#include "PreferencesPages.moc"
