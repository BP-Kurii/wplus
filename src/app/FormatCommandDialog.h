#pragma once

#include <wplus/PluginApi.h>

#include <QDialog>
#include <QTimer>

#include <functional>
#include <optional>

class QLabel;
class QPlainTextEdit;

namespace wplus {

// The dialog of a format command with a form (plugin API 1.49): one row per field and,
// if the form wants it, a preview of the result for the current lines.
class FormatCommandDialog : public QDialog
{
    Q_OBJECT

public:
    // `preview` gets the command's full id (variant id and values) and returns the new text,
    // or nullopt when the command does not apply.
    using Preview = std::function<std::optional<QString>(const QString &id)>;
    FormatCommandDialog(const FormatCommandForm &form, Preview preview, QWidget *parent = nullptr);

    // The variant's id with the "key=value" lines of the fields, as handed to applyCommand.
    QString commandId() const;
    // Sets a field's value (tests); a choice by its value, a check box by "1"/"0".
    void setValue(const QString &key, const QString &value);
    // The preview's text now (computed at once, not after the delay).
    QString previewText();

private:
    void updatePreview();
    QString value(const FormatCommandField &field) const;

    FormatCommandForm m_form;
    Preview m_preview;
    std::vector<QWidget *> m_editors; // one per field
    QPlainTextEdit *m_previewView = nullptr;
    QTimer m_previewTimer;
};

} // namespace wplus
