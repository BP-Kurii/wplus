#include "MacroDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

QString shorten(const QString &text, int max = 60)
{
    QString line = text;
    line.replace(QLatin1Char('\n'), QStringLiteral("↵"));
    line.replace(QLatin1Char('\t'), QStringLiteral("→"));
    return line.size() > max ? line.left(max - 1) + QStringLiteral("…") : line;
}

QLabel *noteLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 0.9);
    label->setFont(font);
    label->setForegroundRole(QPalette::PlaceholderText);
    return label;
}

} // namespace

QString macroScopeName(MacroScope scope)
{
    switch (scope) {
    case MacroScope::Global: return MacroDialog::tr("Global (everywhere)");
    case MacroScope::Project: return MacroDialog::tr("Project (all files of the project)");
    case MacroScope::Folder: return MacroDialog::tr("Folder (and its subfolders)");
    case MacroScope::File: return MacroDialog::tr("This file only");
    }
    return {};
}

QString describeMacroStep(const MacroStep &step, const std::function<QString(const QString &)> &commandName)
{
    switch (step.kind) {
    case MacroStep::Kind::Command: {
        const QString name = commandName ? commandName(step.name) : QString();
        return MacroDialog::tr("Command: %1").arg(name.isEmpty() ? step.name : name);
    }
    case MacroStep::Kind::Key:
        return MacroDialog::tr("Key %1").arg(QKeySequence::fromString(step.name, QKeySequence::PortableText)
                                                 .toString(QKeySequence::NativeText));
    case MacroStep::Kind::Text:
        return MacroDialog::tr("Type “%1”").arg(shorten(step.text));
    case MacroStep::Kind::Search:
        switch (step.searchOp) {
        case MacroStep::SearchOp::FindNext: return MacroDialog::tr("Find next “%1”").arg(shorten(step.query.pattern));
        case MacroStep::SearchOp::FindPrevious: return MacroDialog::tr("Find previous “%1”").arg(shorten(step.query.pattern));
        case MacroStep::SearchOp::Replace:
            return MacroDialog::tr("Replace “%1” with “%2”").arg(shorten(step.query.pattern, 30), shorten(step.replacement, 30));
        case MacroStep::SearchOp::ReplaceAll:
            return MacroDialog::tr("Replace all “%1” with “%2”").arg(shorten(step.query.pattern, 30), shorten(step.replacement, 30));
        }
        break;
    case MacroStep::Kind::Run:
        return MacroDialog::tr("Run: %1").arg(shorten(step.text, 80));
    }
    return {};
}

// ---------------------------------------------------------------------------------------

RunStepDialog::RunStepDialog(const MacroStep &step, QWidget *parent)
    : QDialog(parent)
    , m_command(new QLineEdit(step.text, this))
    , m_folder(new QLineEdit(step.workingDirectory, this))
    , m_shell(new QCheckBox(tr("Run through the shell (cmd.exe /c, /bin/sh -c): built-in commands, pipes, &&"), this))
    , m_saveAll(new QCheckBox(tr("Save all modified documents first"), this))
    , m_stopOnError(new QCheckBox(tr("Stop the macro if the program fails (exit code other than 0)"), this))
{
    setWindowTitle(tr("Program Step"));
    m_command->setObjectName(QStringLiteral("runCommand"));
    m_command->setPlaceholderText(QStringLiteral("cmake --build --preset windows"));
    m_folder->setObjectName(QStringLiteral("runFolder"));
    m_folder->setPlaceholderText(QStringLiteral("$(PROJECT_DIR)"));
    m_shell->setChecked(step.shell);
    m_saveAll->setChecked(step.saveAll);
    m_stopOnError->setChecked(step.stopOnError);
    auto *form = new QFormLayout;
    form->addRow(tr("Command:"), m_command);
    form->addRow(tr("Working folder:"), m_folder);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (m_command->text().trimmed().isEmpty()) {
            m_command->setFocus();
            return;
        }
        QDialog::accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_shell);
    layout->addWidget(m_saveAll);
    layout->addWidget(m_stopOnError);
    layout->addWidget(noteLabel(tr("Variables: $(FILE), $(FILE_DIR), $(FILE_NAME), $(FILE_BASE) (without extension), "
                                   "$(PROJECT_DIR), $(SELECTION), $(LINE); each value stays one argument (quoted "
                                   "automatically). An empty working folder is the project's folder (else the file's). "
                                   "The output appears in Macro > Output."),
                                this));
    layout->addWidget(buttons);
    resize(560, sizeHint().height());
}

MacroStep RunStepDialog::step() const
{
    MacroStep step;
    step.kind = MacroStep::Kind::Run;
    step.text = m_command->text().trimmed();
    step.workingDirectory = m_folder->text().trimmed();
    step.shell = m_shell->isChecked();
    step.saveAll = m_saveAll->isChecked();
    step.stopOnError = m_stopOnError->isChecked();
    return step;
}

// ---------------------------------------------------------------------------------------

MacroDialog::MacroDialog(const Macro &macro, const QKeySequence &shortcut, Context context, QWidget *parent)
    : QDialog(parent)
    , m_context(std::move(context))
    , m_stepData(macro.steps)
    , m_name(new QLineEdit(macro.name, this))
    , m_scope(new QComboBox(this))
    , m_path(new QLineEdit(this))
    , m_browse(new QPushButton(tr("Browse..."), this))
    , m_pathNote(noteLabel(QString(), this))
    , m_shortcut(new QKeySequenceEdit(shortcut, this))
    , m_steps(new QListWidget(this))
    , m_edit(new QPushButton(tr("&Edit..."), this))
    , m_remove(new QPushButton(tr("&Remove"), this))
    , m_up(new QPushButton(tr("Move &Up"), this))
    , m_down(new QPushButton(tr("Move &Down"), this))
{
    setWindowTitle(macro.name.isEmpty() ? tr("Save Macro") : tr("Edit Macro"));
    m_name->setObjectName(QStringLiteral("macroName"));
    m_scope->setObjectName(QStringLiteral("macroScope"));
    m_path->setObjectName(QStringLiteral("macroPath"));
    m_steps->setObjectName(QStringLiteral("macroSteps"));
    m_shortcut->setObjectName(QStringLiteral("macroShortcut"));
    m_shortcut->setClearButtonEnabled(true);
    for (MacroScope scope : {MacroScope::Global, MacroScope::Project, MacroScope::Folder, MacroScope::File})
        m_scope->addItem(macroScopeName(scope), int(scope));
    if (m_context.file.isEmpty()) // an unsaved document: only global macros
        for (int i = 1; i < m_scope->count(); ++i)
            if (macro.scope != MacroScope(m_scope->itemData(i).toInt()))
                qobject_cast<QStandardItemModel *>(m_scope->model())->item(i)->setEnabled(false);
    m_scope->setCurrentIndex(m_scope->findData(int(macro.scope)));
    m_lastScope = macro.scope;
    m_path->setText(QDir::toNativeSeparators(macro.path));
    if (macro.path.isEmpty())
        scopeChanged();
    else
        m_path->setEnabled(macro.scope == MacroScope::Project || macro.scope == MacroScope::Folder);
    m_browse->setEnabled(m_path->isEnabled());
    connect(m_scope, &QComboBox::currentIndexChanged, this, &MacroDialog::scopeChanged);
    connect(m_browse, &QPushButton::clicked, this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Folder of the Macro"), m_path->text());
        if (!folder.isEmpty())
            m_path->setText(QDir::toNativeSeparators(folder));
    });

    auto *pathRow = new QHBoxLayout;
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(m_browse);
    auto *form = new QFormLayout;
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("&Available in:"), m_scope);
    form->addRow(tr("Folder or file:"), pathRow);
    form->addRow(QString(), m_pathNote);
    form->addRow(tr("&Shortcut:"), m_shortcut);

    auto *add = new QPushButton(tr("Add &Program..."), this);
    add->setObjectName(QStringLiteral("macroAddProgram"));
    connect(add, &QPushButton::clicked, this, &MacroDialog::addProgram);
    connect(m_edit, &QPushButton::clicked, this, &MacroDialog::editStep);
    connect(m_remove, &QPushButton::clicked, this, &MacroDialog::removeStep);
    connect(m_up, &QPushButton::clicked, this, [this] { moveStep(-1); });
    connect(m_down, &QPushButton::clicked, this, [this] { moveStep(1); });
    connect(m_steps, &QListWidget::currentRowChanged, this, &MacroDialog::updateButtons);
    connect(m_steps, &QListWidget::itemDoubleClicked, this, &MacroDialog::editStep);
    auto *stepButtons = new QVBoxLayout;
    for (QPushButton *button : {add, m_edit, m_remove, m_up, m_down})
        stepButtons->addWidget(button);
    stepButtons->addStretch();
    auto *stepsBox = new QGroupBox(tr("Steps"), this);
    auto *stepsLayout = new QHBoxLayout(stepsBox);
    stepsLayout->addWidget(m_steps, 1);
    stepsLayout->addLayout(stepButtons);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &MacroDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(stepsBox, 1);
    layout->addWidget(buttons);
    fillSteps(0);
    resize(620, 480);
}

void MacroDialog::scopeChanged()
{
    const auto scope = MacroScope(m_scope->currentData().toInt());
    const QString fileFolder = m_context.file.isEmpty() ? QString() : QFileInfo(m_context.file).absolutePath();
    QString path;
    QString note;
    switch (scope) {
    case MacroScope::Global:
        note = tr("Available in every document.");
        break;
    case MacroScope::Project:
        path = m_context.projectFolder.isEmpty() ? fileFolder : m_context.projectFolder;
        note = m_context.projectFolder.isEmpty() ? tr("No project folder was found (.git, *.sln, CMakeLists.txt ...); "
                                                      "the file's folder is taken.")
                                                 : tr("In all files of this folder and its subfolders.");
        break;
    case MacroScope::Folder:
        path = fileFolder;
        note = tr("In all files of this folder and its subfolders.");
        break;
    case MacroScope::File:
        path = m_context.file;
        note = tr("Only in this file.");
        break;
    }
    // Keep a folder the user chose when switching between Project and Folder.
    const bool folderScope = scope == MacroScope::Project || scope == MacroScope::Folder;
    const bool wasFolder = m_lastScope == MacroScope::Project || m_lastScope == MacroScope::Folder;
    if (!(folderScope && wasFolder && !m_path->text().isEmpty() && m_path->isModified()))
        m_path->setText(QDir::toNativeSeparators(path));
    m_path->setEnabled(folderScope);
    m_browse->setEnabled(folderScope);
    m_pathNote->setText(note);
    m_lastScope = scope;
}

void MacroDialog::fillSteps(int select)
{
    m_steps->clear();
    for (const MacroStep &step : m_stepData)
        m_steps->addItem(describeMacroStep(step, m_context.commandName));
    if (!m_stepData.empty())
        m_steps->setCurrentRow(std::clamp(select, 0, int(m_stepData.size()) - 1));
    updateButtons();
}

void MacroDialog::updateButtons()
{
    const int row = m_steps->currentRow();
    const bool valid = row >= 0 && row < int(m_stepData.size());
    m_edit->setEnabled(valid && m_stepData[size_t(row)].kind == MacroStep::Kind::Run);
    m_remove->setEnabled(valid);
    m_up->setEnabled(valid && row > 0);
    m_down->setEnabled(valid && row + 1 < int(m_stepData.size()));
}

void MacroDialog::addProgram()
{
    MacroStep step;
    step.kind = MacroStep::Kind::Run;
    RunStepDialog dialog(step, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const int at = m_steps->currentRow() < 0 ? int(m_stepData.size()) : m_steps->currentRow() + 1;
    m_stepData.insert(m_stepData.begin() + at, dialog.step());
    fillSteps(at);
}

void MacroDialog::editStep()
{
    const int row = m_steps->currentRow();
    if (row < 0 || row >= int(m_stepData.size()) || m_stepData[size_t(row)].kind != MacroStep::Kind::Run)
        return;
    RunStepDialog dialog(m_stepData[size_t(row)], this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_stepData[size_t(row)] = dialog.step();
    fillSteps(row);
}

void MacroDialog::removeStep()
{
    const int row = m_steps->currentRow();
    if (row < 0 || row >= int(m_stepData.size()))
        return;
    m_stepData.erase(m_stepData.begin() + row);
    fillSteps(row);
}

void MacroDialog::moveStep(int delta)
{
    const int row = m_steps->currentRow();
    const int to = row + delta;
    if (row < 0 || to < 0 || to >= int(m_stepData.size()))
        return;
    std::swap(m_stepData[size_t(row)], m_stepData[size_t(to)]);
    fillSteps(to);
}

Macro MacroDialog::macro() const
{
    Macro macro;
    macro.name = m_name->text().trimmed();
    macro.scope = MacroScope(m_scope->currentData().toInt());
    macro.path = macro.scope == MacroScope::Global ? QString() : QDir::fromNativeSeparators(m_path->text().trimmed());
    macro.steps = m_stepData;
    return macro;
}

QKeySequence MacroDialog::shortcut() const
{
    return m_shortcut->keySequence();
}

void MacroDialog::accept()
{
    const Macro result = macro();
    QString problem;
    if (result.name.isEmpty())
        problem = tr("Please give the macro a name.");
    else if (result.name.contains(QLatin1Char(':')))
        problem = tr("The name cannot contain \":\".");
    else if (result.steps.empty())
        problem = tr("The macro has no steps. Record one first or add a program.");
    else if ((result.scope == MacroScope::Project || result.scope == MacroScope::Folder) && !QFileInfo(result.path).isDir())
        problem = tr("The folder %1 does not exist.").arg(QDir::toNativeSeparators(result.path));
    else if (result.scope == MacroScope::File && result.path.isEmpty())
        problem = tr("An unsaved document has no file: save it first, or make the macro global.");
    if (!problem.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), problem);
        return;
    }
    QDialog::accept();
}

// ---------------------------------------------------------------------------------------

ManageMacrosDialog::ManageMacrosDialog(MacroStore *store, QWidget *parent)
    : QDialog(parent)
    , m_store(store)
    , m_tree(new QTreeWidget(this))
    , m_edit(new QPushButton(tr("&Edit..."), this))
    , m_delete(new QPushButton(tr("&Delete"), this))
    , m_run(new QPushButton(tr("&Run"), this))
{
    setWindowTitle(tr("Manage Macros"));
    m_tree->setObjectName(QStringLiteral("macroTree"));
    m_tree->setHeaderLabels({tr("Macro"), tr("Steps")});
    m_tree->setRootIsDecorated(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setStretchLastSection(false);
    m_run->setToolTip(tr("Runs the macro on the current document"));
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &ManageMacrosDialog::updateButtons);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this] {
        if (const Macro *macro = selectedMacro())
            emit editRequested(*macro);
    });
    connect(m_edit, &QPushButton::clicked, this, [this] {
        if (const Macro *macro = selectedMacro())
            emit editRequested(*macro);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] { deleteSelected(true); });
    connect(m_run, &QPushButton::clicked, this, [this] {
        if (const Macro *macro = selectedMacro())
            emit runRequested(*macro);
    });
    auto *buttons = new QVBoxLayout;
    for (QPushButton *button : {m_edit, m_delete, m_run})
        buttons->addWidget(button);
    buttons->addStretch();
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *row = new QHBoxLayout;
    row->addWidget(m_tree, 1);
    row->addLayout(buttons);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(row, 1);
    layout->addWidget(noteLabel(tr("Macros are kept in w+'s data folder, not in the projects. A folder that was moved "
                                   "or deleted is marked; edit its macros to give them a new folder."),
                                this));
    layout->addWidget(close);
    resize(640, 440);
    reload();
}

void ManageMacrosDialog::reload()
{
    m_macros = m_store->all();
    m_tree->clear();
    QTreeWidgetItem *global = nullptr;
    QHash<QString, QTreeWidgetItem *> groups;
    for (size_t i = 0; i < m_macros.size(); ++i) {
        const Macro &macro = m_macros[i];
        QTreeWidgetItem *parent = nullptr;
        if (macro.scope == MacroScope::Global) {
            if (!global) {
                global = new QTreeWidgetItem(m_tree, {tr("Global")});
                global->setFlags(Qt::ItemIsEnabled);
            }
            parent = global;
        } else {
            const QString key = macroScopeKey(macro.scope == MacroScope::File ? MacroScope::File : MacroScope::Folder)
                              + macro.path;
            parent = groups.value(key);
            if (!parent) {
                const bool exists = macro.scope == MacroScope::File ? QFileInfo(macro.path).isFile() : QFileInfo(macro.path).isDir();
                QString title = QDir::toNativeSeparators(macro.path);
                if (!exists)
                    title += QLatin1Char(' ') + tr("(missing)");
                parent = new QTreeWidgetItem(m_tree, {title});
                parent->setFlags(Qt::ItemIsEnabled);
                parent->setToolTip(0, title);
                if (!exists)
                    parent->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
                groups.insert(key, parent);
            }
        }
        QString text = macro.name;
        if (macro.scope == MacroScope::Project)
            text += QLatin1Char(' ') + tr("[project]");
        auto *item = new QTreeWidgetItem(parent, {text, QString::number(macro.steps.size())});
        item->setData(0, Qt::UserRole, qulonglong(i));
    }
    m_tree->expandAll();
    m_tree->resizeColumnToContents(1);
    updateButtons();
}

const Macro *ManageMacrosDialog::selectedMacro() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item || !item->data(0, Qt::UserRole).isValid())
        return nullptr;
    const size_t index = item->data(0, Qt::UserRole).toULongLong();
    return index < m_macros.size() ? &m_macros[index] : nullptr;
}

void ManageMacrosDialog::deleteSelected(bool ask)
{
    const Macro *macro = selectedMacro();
    if (!macro)
        return;
    if (ask && QMessageBox::question(this, tr("Delete Macro"), tr("Delete the macro \"%1\"?").arg(macro->name))
                   != QMessageBox::Yes)
        return;
    QString error;
    if (!m_store->remove(*macro, &error)) {
        QMessageBox::warning(this, tr("Delete Macro"), error);
        return;
    }
    reload();
    emit changed();
}

void ManageMacrosDialog::updateButtons()
{
    const bool selected = selectedMacro() != nullptr;
    m_edit->setEnabled(selected);
    m_delete->setEnabled(selected);
    m_run->setEnabled(selected);
}

// ---------------------------------------------------------------------------------------

RunMultipleDialog::RunMultipleDialog(const std::vector<Macro> &macros, QWidget *parent)
    : QDialog(parent)
    , m_macro(new QComboBox(this))
    , m_count(new QRadioButton(tr("Run"), this))
    , m_end(new QRadioButton(tr("Run until the end of the file"), this))
    , m_times(new QSpinBox(this))
{
    setWindowTitle(tr("Run Macro Multiple Times"));
    m_macro->setObjectName(QStringLiteral("runMultipleMacro"));
    m_times->setObjectName(QStringLiteral("runMultipleTimes"));
    for (const Macro &macro : macros)
        m_macro->addItem(macro.name);
    m_times->setRange(1, 1000000);
    m_times->setValue(1);
    m_times->setSuffix(tr(" times"));
    m_count->setChecked(true);
    connect(m_count, &QRadioButton::toggled, m_times, &QSpinBox::setEnabled);
    auto *countRow = new QHBoxLayout;
    countRow->addWidget(m_count);
    countRow->addWidget(m_times);
    countRow->addStretch();
    auto *form = new QFormLayout;
    form->addRow(tr("&Macro:"), m_macro);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addLayout(countRow);
    layout->addWidget(m_end);
    layout->addWidget(buttons);
}

int RunMultipleDialog::macroIndex() const
{
    return m_macro->currentIndex();
}

int RunMultipleDialog::times() const
{
    return m_end->isChecked() ? 1000000 : m_times->value();
}

bool RunMultipleDialog::untilEnd() const
{
    return m_end->isChecked();
}

} // namespace wplus
