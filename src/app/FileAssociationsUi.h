#pragma once

#include "FileAssociations.h"
#include "PreferencesDialog.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace wplus {

// The context menu entry, in the user's language.
QString associationMenuText();
// What the settings choose, as options for FileAssociations.
AssociationOptions associationOptions(const AppSettingsValues &values);
// Registers or removes for the user, or (Windows) for all users with a UAC prompt.
bool registerAssociations(const AssociationOptions &options, bool allUsers, QString *error);
bool removeAssociations(bool allUsers, QString *error);

// Preferences > File Associations: the file types, "Edit with w+" in the context
// menu, "Open with", for this user or all users, register and remove (one click).
class FileAssociationsPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit FileAssociationsPage(QWidget *parent = nullptr);
    void load(const AppSettingsValues &values) override;
    void store(AppSettingsValues &values) const override;

    // The options as chosen on the page (also for the buttons).
    AssociationOptions options() const;
    bool allUsers() const;

private:
    void updateStatus();
    void registerNow();
    void removeNow();

    QTreeWidget *m_types;
    QLineEdit *m_other;
    QComboBox *m_contextMenu;
    QCheckBox *m_openWith;
    QCheckBox *m_allUsers;
    QLabel *m_status;
};

// The question at the first start, as WinRAR and Notepad++ ask it: "Edit with w+" in the
// context menu and "Open with" for text files; never the default program.
class FileAssociationsOffer : public QDialog
{
    Q_OBJECT

public:
    explicit FileAssociationsOffer(QWidget *parent = nullptr);
    enum class Answer { SetUp, Later, Never };
    Answer answer() const { return m_answer; }
    bool contextMenu() const;
    bool openWith() const;

private:
    QCheckBox *m_contextMenu;
    QCheckBox *m_openWith;
    Answer m_answer = Answer::Later;
};

} // namespace wplus
