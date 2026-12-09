#pragma once

#include "ApiDefinitions.h"

#include <QMap>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace wplus {

// The authentication of a request or group in Manage APIs: the kind
// (inherit, none, Basic, Bearer, API key, OAuth 2.0) and its fields. Secret fields are
// password fields that start empty ("(stored)"): a typed value goes to the secret store
// on OK of the dialog.
class ApiAuthEditor : public QWidget
{
    Q_OBJECT

public:
    explicit ApiAuthEditor(QWidget *parent = nullptr);

    // `pending`: secret values typed earlier in this dialog (not stored yet).
    void setAuth(const ApiAuth &auth, const QMap<QString, QString> &pending, bool topLevel);
    // The authentication as edited, without secret values; storedSecrets lists the secret
    // fields that have (or will have) a value.
    ApiAuth auth() const;
    // Secret values typed since setAuth().
    QMap<QString, QString> typedSecrets() const;

    QComboBox *kindBox() const { return m_kind; }
    QComboBox *grantBox() const { return m_grant; }
    QLineEdit *field(const QString &name) const { return m_fields.value(name); }
    QCheckBox *keyInQueryBox() const { return m_keyInQuery; }

signals:
    void forgetTokenRequested();

private:
    void updateRows();

    QComboBox *m_kind;
    QComboBox *m_grant;
    QCheckBox *m_keyInQuery;
    QCheckBox *m_secretInBody;
    QPushButton *m_forget;
    QLabel *m_note;
    QFormLayout *m_form;
    QMap<QString, QLineEdit *> m_fields;
    QStringList m_stored; // secret fields with a value when set
    bool m_topLevel = false;
};

namespace Api {
// Problems of an authentication (empty: fine), e.g. "OAuth 2.0 needs a token URL".
QStringList validateAuth(const ApiAuth &auth);
} // namespace Api

} // namespace wplus
