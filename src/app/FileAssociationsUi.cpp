#include "FileAssociationsUi.h"

#include "AppSettings.h"
#include "UiColors.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

QLabel *noteLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    makeNote(label);
    return label;
}

} // namespace

QString associationMenuText()
{
    return QCoreApplication::translate("wplus::FileAssociationsPage", "Edit with w+");
}

AssociationOptions associationOptions(const AppSettingsValues &values)
{
    AssociationOptions options;
    options.extensions = values.associationExtensions.isEmpty() ? FileAssociations::defaultExtensions() : values.associationExtensions;
    options.contextMenu = AssociationOptions::ContextMenu(std::clamp(values.associationContextMenu, 0, 2));
    options.openWith = values.associationOpenWith;
    options.menuText = associationMenuText();
    return options;
}

bool registerAssociations(const AssociationOptions &options, bool allUsers, QString *error)
{
#ifdef Q_OS_WIN
    if (allUsers)
        return FileAssociations::runElevated(options, false, error);
#else
    Q_UNUSED(allUsers)
#endif
    return FileAssociations::forUser().apply(options, error);
}

bool removeAssociations(bool allUsers, QString *error)
{
#ifdef Q_OS_WIN
    if (allUsers)
        return FileAssociations::runElevated({}, true, error);
#else
    Q_UNUSED(allUsers)
#endif
    return FileAssociations::forUser().remove(error);
}

// ---------------------------------------------------------------- the page

FileAssociationsPage::FileAssociationsPage(QWidget *parent)
    : PreferencesPage(parent)
    , m_types(new QTreeWidget(this))
    , m_other(new QLineEdit(this))
    , m_contextMenu(new QComboBox(this))
    , m_openWith(new QCheckBox(tr("List w+ under \"Open with\" for these file types"), this))
    , m_allUsers(new QCheckBox(tr("For all users of this computer (asks for administrator rights)"), this))
    , m_status(new QLabel(this))
{
    m_types->setObjectName(QStringLiteral("associationTypes"));
    m_types->setHeaderHidden(true);
    m_types->setMinimumHeight(170);
    for (const auto &[group, extensions] : FileAssociations::groups()) {
        auto *groupItem = new QTreeWidgetItem(m_types, {group});
        groupItem->setFlags(groupItem->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        for (const QString &extension : extensions) {
            auto *item = new QTreeWidgetItem(groupItem, {QStringLiteral(".") + extension});
            item->setData(0, Qt::UserRole, extension);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Unchecked);
        }
    }
    m_other->setObjectName(QStringLiteral("associationOther"));
    m_other->setPlaceholderText(tr("e.g. nfo; tpl; reg"));
    m_contextMenu->setObjectName(QStringLiteral("associationContextMenu"));
    m_contextMenu->addItem(tr("For all files"), int(AssociationOptions::ContextMenu::AllFiles));
    m_contextMenu->addItem(tr("For the file types chosen here"), int(AssociationOptions::ContextMenu::Types));
    m_contextMenu->addItem(tr("Not at all"), int(AssociationOptions::ContextMenu::Off));
    m_openWith->setObjectName(QStringLiteral("associationOpenWith"));
    m_allUsers->setObjectName(QStringLiteral("associationAllUsers"));
#ifndef Q_OS_WIN
    m_allUsers->hide(); // per user only (no root rights needed)
#endif
    m_status->setObjectName(QStringLiteral("associationStatus"));
    m_status->setWordWrap(true);
    connect(m_allUsers, &QCheckBox::toggled, this, &FileAssociationsPage::updateStatus);

    auto *types = new QGroupBox(tr("File types"), this);
    auto *typesForm = new QFormLayout(types);
    typesForm->addRow(m_types);
    typesForm->addRow(tr("More extensions:"), m_other);

    auto *entries = new QGroupBox(tr("Entries in the file manager"), this);
    auto *entriesForm = new QFormLayout(entries);
    entriesForm->addRow(tr("\"%1\" in the context menu:").arg(associationMenuText()), m_contextMenu);
    entriesForm->addRow(m_openWith);
    entriesForm->addRow(m_allUsers);
#ifdef Q_OS_WIN
    entriesForm->addRow(noteLabel(tr("w+ never becomes the default program: double-clicking a file still opens the "
                                     "program it opens now. Windows 11 shows the entry under \"Show more options\" "
                                     "(Shift+F10)."),
                                  entries));
#else
    entriesForm->addRow(noteLabel(tr("w+ never becomes the default program. \"Open with\" works in every desktop; the "
                                     "context menu entry is added for Nautilus, Nemo, Caja, Dolphin, Thunar and COSMIC "
                                     "Files (which shows it for all files and after it was restarted)."),
                                  entries));
#endif

    auto *registerButton = new QPushButton(tr("&Register Now"), this);
    registerButton->setObjectName(QStringLiteral("associationRegister"));
    auto *removeButton = new QPushButton(tr("Remove &All Entries"), this);
    removeButton->setObjectName(QStringLiteral("associationRemove"));
    connect(registerButton, &QPushButton::clicked, this, &FileAssociationsPage::registerNow);
    connect(removeButton, &QPushButton::clicked, this, &FileAssociationsPage::removeNow);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(registerButton);
    buttons->addWidget(removeButton);
    buttons->addStretch();

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(types);
    layout->addWidget(entries);
    layout->addLayout(buttons);
    layout->addWidget(m_status);
    layout->addStretch();
}

void FileAssociationsPage::load(const AppSettingsValues &values)
{
    const QStringList chosen = values.associationExtensions.isEmpty() ? FileAssociations::defaultExtensions()
                                                                      : values.associationExtensions;
    QStringList other = chosen;
    for (int g = 0; g < m_types->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_types->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i) {
            const QString extension = group->child(i)->data(0, Qt::UserRole).toString();
            group->child(i)->setCheckState(0, chosen.contains(extension) ? Qt::Checked : Qt::Unchecked);
            other.removeAll(extension);
        }
    }
    m_other->setText(other.join(QStringLiteral("; ")));
    m_contextMenu->setCurrentIndex(m_contextMenu->findData(values.associationContextMenu));
    m_openWith->setChecked(values.associationOpenWith);
    m_allUsers->setChecked(values.associationAllUsers);
    updateStatus();
}

void FileAssociationsPage::store(AppSettingsValues &values) const
{
    const AssociationOptions chosen = options();
    values.associationExtensions = chosen.extensions == FileAssociations::defaultExtensions() ? QStringList() : chosen.extensions;
    values.associationContextMenu = int(chosen.contextMenu);
    values.associationOpenWith = chosen.openWith;
    values.associationAllUsers = allUsers();
}

AssociationOptions FileAssociationsPage::options() const
{
    AssociationOptions options;
    for (int g = 0; g < m_types->topLevelItemCount(); ++g) {
        const QTreeWidgetItem *group = m_types->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i)
            if (group->child(i)->checkState(0) == Qt::Checked)
                options.extensions << group->child(i)->data(0, Qt::UserRole).toString();
    }
    for (const QString &extension : FileAssociations::parseExtensions(m_other->text()))
        if (!options.extensions.contains(extension))
            options.extensions << extension;
    options.contextMenu = AssociationOptions::ContextMenu(m_contextMenu->currentData().toInt());
    options.openWith = m_openWith->isChecked();
    options.menuText = associationMenuText();
    return options;
}

bool FileAssociationsPage::allUsers() const
{
#ifdef Q_OS_WIN
    return m_allUsers->isChecked();
#else
    return false;
#endif
}

void FileAssociationsPage::updateStatus()
{
    // Read only: what the registry or the files say now.
    const AssociationState state = (allUsers() ? FileAssociations::forAllUsers() : FileAssociations::forUser()).state();
    if (!state.registered) {
        m_status->setText(tr("Nothing is registered yet."));
        return;
    }
    QString text;
    switch (state.options.contextMenu) {
    case AssociationOptions::ContextMenu::AllFiles: text = tr("Registered: the context menu entry for all files"); break;
    case AssociationOptions::ContextMenu::Types: text = tr("Registered: the context menu entry for %n file type(s)", nullptr, int(state.options.extensions.size())); break;
    case AssociationOptions::ContextMenu::Off: text = tr("Registered: no context menu entry"); break;
    }
    if (state.options.openWith)
        text += tr(", \"Open with\" for %n file type(s)", nullptr, int(state.options.extensions.size()));
    text += QLatin1Char('.');
    const QString here = QDir::toNativeSeparators(QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath());
    if (!state.program.isEmpty() && QFileInfo(state.program) != QFileInfo(here))
        text += QLatin1Char(' ') + tr("The entries start %1, not this w+: register again to update them.").arg(state.program);
    m_status->setText(text);
}

void FileAssociationsPage::registerNow()
{
    QString error;
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const bool done = registerAssociations(options(), allUsers(), &error);
    QGuiApplication::restoreOverrideCursor();
    if (!done)
        QMessageBox::warning(this, tr("File Associations"), error);
    updateStatus();
}

void FileAssociationsPage::removeNow()
{
    QString error;
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const bool done = removeAssociations(allUsers(), &error);
    QGuiApplication::restoreOverrideCursor();
    if (!done)
        QMessageBox::warning(this, tr("File Associations"), error);
    updateStatus();
}

// ---------------------------------------------------------------- the first start

FileAssociationsOffer::FileAssociationsOffer(QWidget *parent)
    : QDialog(parent)
    , m_contextMenu(new QCheckBox(this))
    , m_openWith(new QCheckBox(this))
{
    setWindowTitle(tr("w+ in the File Manager"));
    m_contextMenu->setObjectName(QStringLiteral("offerContextMenu"));
    m_contextMenu->setText(tr("Add \"%1\" to the context menu of all files").arg(associationMenuText()));
    m_contextMenu->setChecked(true);
    m_openWith->setObjectName(QStringLiteral("offerOpenWith"));
    m_openWith->setText(tr("List w+ under \"Open with\" for text, data, web and script files"));
    m_openWith->setChecked(true);

    auto *intro = new QLabel(tr("Should w+ be easy to reach from the file manager? It does not become the default "
                                "program of any file type. Everything can be changed or removed later under "
                                "Preferences > File Associations."),
                             this);
    intro->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(this);
    QPushButton *setUp = buttons->addButton(tr("&Set Up"), QDialogButtonBox::AcceptRole);
    setUp->setObjectName(QStringLiteral("offerSetUp"));
    QPushButton *later = buttons->addButton(tr("&Later"), QDialogButtonBox::RejectRole);
    later->setObjectName(QStringLiteral("offerLater"));
    QPushButton *never = buttons->addButton(tr("&Don't Ask Again"), QDialogButtonBox::DestructiveRole);
    never->setObjectName(QStringLiteral("offerNever"));
    connect(setUp, &QPushButton::clicked, this, [this] { m_answer = Answer::SetUp; accept(); });
    connect(later, &QPushButton::clicked, this, [this] { m_answer = Answer::Later; reject(); });
    connect(never, &QPushButton::clicked, this, [this] { m_answer = Answer::Never; reject(); });
    setUp->setDefault(true);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_contextMenu);
    layout->addWidget(m_openWith);
    layout->addWidget(buttons);
}

bool FileAssociationsOffer::contextMenu() const
{
    return m_contextMenu->isChecked();
}

bool FileAssociationsOffer::openWith() const
{
    return m_openWith->isChecked();
}

} // namespace wplus
