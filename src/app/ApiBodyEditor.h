#pragma once

#include "ApiDefinitions.h"

#include <QWidget>

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QStackedWidget;
class QTableWidget;

namespace wplus {

// The Body tab of Manage APIs: the kind of body and its editor - raw
// text with a content type, a form (key/value table), multipart (text and file fields) or
// a file sent as it is.
class ApiBodyEditor : public QWidget
{
    Q_OBJECT

public:
    enum Column { NameColumn, ValueColumn, FileColumn, TypeColumn };

    explicit ApiBodyEditor(QWidget *parent = nullptr);

    void load(const ApiDefinition &definition);
    void storeInto(ApiDefinition &definition) const; // kind, content type, body, fields, file

    QComboBox *kindBox() const { return m_kind; }
    QComboBox *contentTypeBox() const { return m_contentType; }
    QPlainTextEdit *bodyEdit() const { return m_body; }
    QTableWidget *formTable() const { return m_form; }
    QTableWidget *multipartTable() const { return m_multipart; }
    QLineEdit *fileEdit() const { return m_file; }
    // For tests and the buttons.
    int addFormField(const QString &name = {}, const QString &value = {});
    int addMultipartField(const ApiFormField &field);

private:
    QComboBox *m_kind;
    QStackedWidget *m_stack;
    QComboBox *m_contentType;
    QPlainTextEdit *m_body;
    QTableWidget *m_form;
    QTableWidget *m_multipart;
    QLineEdit *m_file;
    QLineEdit *m_fileType;
};

} // namespace wplus
