#pragma once

#include "AppliedStructure.h"
#include "editor/BinaryAnalysis.h"

#include <QDialog>
#include <QTimer>

#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QDialogButtonBox;

namespace wplus {

// Hex view > Apply Structure Here...: C structures or an 010 Editor template, typed,
// pasted or from a file in <data>/structs, applied as a whole or as one type at an offset.
class StructureDialog : public QDialog
{
    Q_OBJECT

public:
    // `folder`: the user's structures (<data>/structs); `preset`: the last one used, with the
    // offset where the menu was opened.
    StructureDialog(const QString &folder, const AppliedStructure &preset, QWidget *parent = nullptr);

    AppliedStructure structure() const;

    // The folder of the user's structures and templates in the data folder.
    static QString folder(const QString &dataDirectory);
    // The parsed definition as a layer for the binary analysis (includes are looked for next to
    // its file, then in `folder`). nullopt and `error` if it cannot be read.
    static std::optional<BinaryAnalysis::Overlay> overlayFor(const AppliedStructure &structure, const QString &folder,
                                                             QString *error);
    // The text of a definition's file (UTF-8, else Latin-1); nullopt if it cannot be read.
    static std::optional<QString> readText(const QString &path);
    // The template of `folder` (*.bt) that 010 Editor would run on a file by itself: its "File
    // Mask" and "ID Bytes" both match, else the mask, else the ID bytes; by file name among equals.
    // Only the templates' heads are read, kept per file until it changes.
    static std::optional<AppliedStructure> automaticFor(const QString &folder, const QString &filePath, QByteArrayView head);

private:
    void fillFiles(const QString &select);
    void loadFile(const QString &path);
    void openFile();
    void saveAs();
    void parseNow();
    void typeChosen();

    QString m_folder;
    QString m_file;     // the file the text came from ("" typed)
    QString m_fileText; // its text as read, to notice changes
    QComboBox *m_files = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QLabel *m_status = nullptr;
    QComboBox *m_type = nullptr;
    QLineEdit *m_offset = nullptr;
    QComboBox *m_order = nullptr;
    QCheckBox *m_aligned = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
    QTimer m_parseTimer;
    QString m_presetType;
    qint64 m_caretOffset = 0;
};

} // namespace wplus
