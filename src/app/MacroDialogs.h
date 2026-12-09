#pragma once

#include "core/Macro.h"

#include <QDialog>
#include <QKeySequence>

#include <functional>

#include <vector>

class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

class MacroStore;

// A step in words for lists: "Type “abc”", "Key Ctrl+Left", "Command: Upper Case",
// "Run: cmake --build .".
QString describeMacroStep(const MacroStep &step, const std::function<QString(const QString &)> &commandName = {});
QString macroScopeName(MacroScope scope);

// One program step: command line, working folder and options (Macro > New Program Macro).
class RunStepDialog : public QDialog
{
    Q_OBJECT

public:
    explicit RunStepDialog(const MacroStep &step, QWidget *parent = nullptr);
    MacroStep step() const;

private:
    QLineEdit *m_command;
    QLineEdit *m_folder;
    QCheckBox *m_shell;
    QCheckBox *m_saveAll;
    QCheckBox *m_stopOnError;
};

// Saving or editing a macro: name, where it is available (global, the project, the folder,
// this file), its shortcut and its steps (programs added, steps removed or moved).
class MacroDialog : public QDialog
{
    Q_OBJECT

public:
    struct Context
    {
        QString file;          // the current document, empty: unsaved
        QString projectFolder; // its project, empty: none found
        std::function<QString(const QString &)> commandName;
    };
    MacroDialog(const Macro &macro, const QKeySequence &shortcut, Context context, QWidget *parent = nullptr);

    Macro macro() const;
    QKeySequence shortcut() const;

    QLineEdit *nameEdit() const { return m_name; }
    QComboBox *scopeBox() const { return m_scope; }
    QLineEdit *pathEdit() const { return m_path; }
    QListWidget *stepList() const { return m_steps; }

    void accept() override;

private:
    void scopeChanged();
    void fillSteps(int select);
    void addProgram();
    void editStep();
    void removeStep();
    void moveStep(int delta);
    void updateButtons();

    Context m_context;
    std::vector<MacroStep> m_stepData;
    QLineEdit *m_name;
    QComboBox *m_scope;
    QLineEdit *m_path;
    QPushButton *m_browse;
    QLabel *m_pathNote;
    QKeySequenceEdit *m_shortcut;
    QListWidget *m_steps;
    QPushButton *m_edit;
    QPushButton *m_remove;
    QPushButton *m_up;
    QPushButton *m_down;
    MacroScope m_lastScope = MacroScope::Global;
};

// All macros of the store, by where they are available; folders that no longer exist are
// marked. Edit, delete, run (on the current document).
class ManageMacrosDialog : public QDialog
{
    Q_OBJECT

public:
    ManageMacrosDialog(MacroStore *store, QWidget *parent = nullptr);

    void reload();
    QTreeWidget *tree() const { return m_tree; }
    const Macro *selectedMacro() const;
    void deleteSelected(bool ask = true);

signals:
    void editRequested(const wplus::Macro &macro);
    void runRequested(const wplus::Macro &macro);
    void changed();

private:
    void updateButtons();

    MacroStore *m_store;
    std::vector<Macro> m_macros;
    QTreeWidget *m_tree;
    QPushButton *m_edit;
    QPushButton *m_delete;
    QPushButton *m_run;
};

// Macro > Run Macro Multiple Times: which macro, how often or until the end of the file.
class RunMultipleDialog : public QDialog
{
    Q_OBJECT

public:
    // `macros`: the recorded one (if any) first, then the available ones.
    RunMultipleDialog(const std::vector<Macro> &macros, QWidget *parent = nullptr);

    int macroIndex() const;
    int times() const;
    bool untilEnd() const;

private:
    QComboBox *m_macro;
    QRadioButton *m_count;
    QRadioButton *m_end;
    QSpinBox *m_times;
};

} // namespace wplus
