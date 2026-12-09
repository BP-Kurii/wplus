#include "SettingsProfilesPage.h"

#include "AppSettings.h"
#include "SettingsProfiles.h"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace wplus {

namespace {

// A list with its buttons to the right.
QGroupBox *group(const QString &title, QListWidget *list, const QList<QPushButton *> &buttons, QWidget *parent)
{
    auto *box = new QGroupBox(title, parent);
    auto *layout = new QHBoxLayout(box);
    layout->addWidget(list, 1);
    auto *column = new QVBoxLayout;
    for (QPushButton *button : buttons)
        column->addWidget(button);
    column->addStretch();
    layout->addLayout(column);
    return box;
}

} // namespace

SettingsProfilesPage::SettingsProfilesPage(AppSettings *settings, QWidget *parent)
    : PreferencesPage(parent)
    , m_settings(settings)
    , m_profiles(new QListWidget(this))
    , m_points(new QListWidget(this))
    , m_temporary(new QLabel(this))
    , m_keep(new QPushButton(tr("&Keep Them"), this))
    , m_revert(new QPushButton(tr("&Undo Them"), this))
{
    m_profiles->setObjectName(QStringLiteral("profileList"));
    m_points->setObjectName(QStringLiteral("restorePointList"));
    m_keep->setObjectName(QStringLiteral("keepTemporary"));
    m_revert->setObjectName(QStringLiteral("revertTemporary"));
    m_temporary->setWordWrap(true);

    auto *load = new QPushButton(tr("&Load"), this);
    load->setObjectName(QStringLiteral("loadProfile"));
    auto *save = new QPushButton(tr("&Save Current As..."), this);
    save->setObjectName(QStringLiteral("saveProfile"));
    auto *deleteProfile = new QPushButton(tr("&Delete"), this);
    deleteProfile->setObjectName(QStringLiteral("deleteProfile"));
    auto *create = new QPushButton(tr("&Create..."), this);
    create->setObjectName(QStringLiteral("createPoint"));
    auto *apply = new QPushButton(tr("&Restore"), this);
    apply->setObjectName(QStringLiteral("applyPoint"));
    auto *deletePoint = new QPushButton(tr("D&elete"), this);
    deletePoint->setObjectName(QStringLiteral("deletePoint"));

    auto *note = new QLabel(tr("A profile holds settings to load again, also only some of them (the command line can save a "
                               "part). A restore point holds all settings as they were. The command line uses the same files. "
                               "These buttons act at once: saving takes the settings as the other pages show them."),
                            this);
    note->setWordWrap(true);

    auto *temporary = new QHBoxLayout;
    temporary->addWidget(m_temporary, 1);
    temporary->addWidget(m_keep);
    temporary->addWidget(m_revert);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(note);
    layout->addWidget(group(tr("Profiles"), m_profiles, {load, save, deleteProfile}, this));
    layout->addWidget(group(tr("Restore points"), m_points, {apply, create, deletePoint}, this));
    layout->addLayout(temporary);

    const auto selected = [](QListWidget *list) {
        return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
    };
    connect(load, &QPushButton::clicked, this, [this, selected] {
        QString error;
        const QString name = selected(m_profiles);
        if (name.isEmpty())
            return;
        if (!SettingsProfiles(m_settings).loadProfile(name, false, &error))
            report(error);
        replaced();
    });
    connect(save, &QPushButton::clicked, this, [this] {
        const QString name = askName(tr("Save Settings as Profile"));
        if (name.isEmpty())
            return;
        if (m_beforeSaving)
            m_beforeSaving();
        QString error;
        if (!SettingsProfiles(m_settings).saveProfile(name, {}, true, &error))
            report(error);
        refresh();
    });
    connect(deleteProfile, &QPushButton::clicked, this, [this, selected] {
        QString error;
        if (const QString name = selected(m_profiles); !name.isEmpty() && !SettingsProfiles(m_settings).deleteProfile(name, &error))
            report(error);
        refresh();
    });
    connect(create, &QPushButton::clicked, this, [this] {
        const QString name = askName(tr("Create a Restore Point"));
        if (name.isEmpty())
            return;
        if (m_beforeSaving)
            m_beforeSaving();
        QString error;
        if (name == SettingsProfiles::temporaryPoint() || !SettingsProfiles(m_settings).createPoint(name, true, &error))
            report(error.isEmpty() ? tr("\"temporary\" belongs to the command line's temporary changes.") : error);
        refresh();
    });
    connect(apply, &QPushButton::clicked, this, [this, selected] {
        QString error;
        const QString name = selected(m_points);
        if (name.isEmpty())
            return;
        if (!SettingsProfiles(m_settings).applyPoint(name, &error))
            report(error);
        replaced();
    });
    connect(deletePoint, &QPushButton::clicked, this, [this, selected] {
        QString error;
        if (const QString name = selected(m_points); !name.isEmpty() && !SettingsProfiles(m_settings).deletePoint(name, &error))
            report(error);
        refresh();
    });
    for (QPushButton *button : {m_keep, m_revert}) {
        connect(button, &QPushButton::clicked, this, [this, button] {
            SettingsProfiles(m_settings).endTemporary(button == m_revert);
            replaced();
        });
    }
    refresh();
}

void SettingsProfilesPage::load(const AppSettingsValues &)
{
    refresh();
}

void SettingsProfilesPage::replaced()
{
    if (m_afterReplacing)
        m_afterReplacing(); // every page reads the settings again (refreshes this one too)
    else
        refresh();
}

void SettingsProfilesPage::refresh()
{
    SettingsProfiles profiles(m_settings);
    const QString currentProfile = m_profiles->currentItem() ? m_profiles->currentItem()->data(Qt::UserRole).toString() : QString();
    m_profiles->clear();
    for (const QString &name : profiles.profiles()) {
        auto *item = new QListWidgetItem(name, m_profiles);
        item->setData(Qt::UserRole, name);
        if (name == currentProfile)
            m_profiles->setCurrentItem(item);
    }
    m_points->clear();
    for (const SettingsProfiles::Point &point : profiles.points()) {
        if (point.name == SettingsProfiles::temporaryPoint())
            continue; // shown below as the temporary changes
        auto *item = new QListWidgetItem(tr("%1  (%2)").arg(point.name, QLocale().toString(point.created, QLocale::ShortFormat)), m_points);
        item->setData(Qt::UserRole, point.name);
    }
    const bool temporary = profiles.hasTemporaryChanges();
    m_temporary->setText(temporary ? tr("The command line changed settings for this session only: they are undone when w+ ends.")
                                   : tr("No temporary changes."));
    m_keep->setEnabled(temporary);
    m_revert->setEnabled(temporary);
}

QString SettingsProfilesPage::askName(const QString &title)
{
    QString name = m_ask ? m_ask(title) : QInputDialog::getText(this, title, tr("Name (letters, digits, space, '.', '_', '-'):"));
    name = name.trimmed();
    if (!name.isEmpty() && !SettingsProfiles::isValidName(name)) {
        report(tr("\"%1\" cannot be used as a name: letters, digits, space, '.', '_' and '-' only.").arg(name));
        return {};
    }
    return name;
}

void SettingsProfilesPage::report(const QString &error)
{
    if (m_ask) // tests
        return;
    QMessageBox::warning(this, tr("Profiles"), error);
}

} // namespace wplus
