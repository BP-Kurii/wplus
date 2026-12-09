#pragma once

#include "ApiDefinitions.h"

#include <QWidget>

class QComboBox;
class QFormLayout;
class QLineEdit;
class QListWidget;
class QSpinBox;

namespace wplus {

class ApiTrustStore;

// The Connection tab of Manage APIs: the certificate check (inherit,
// verify, accept a self-signed certificate on first use), a client certificate with its
// password (secret store), and the certificates remembered so far (to forget one).
class ApiConnectionEditor : public QWidget
{
    Q_OBJECT

public:
    explicit ApiConnectionEditor(QWidget *parent = nullptr);

    void setTrustStore(ApiTrustStore *trust); // the remembered certificates (may be null)
    // `passwordPending`: a password was typed earlier in this dialog.
    void setConnection(const ApiConnection &connection, bool passwordPending, bool topLevel);
    ApiConnection connection() const; // passwordStored includes a typed password
    QString typedPassword() const;

    QComboBox *certificatesBox() const { return m_certificates; }
    QLineEdit *certificateEdit() const { return m_certificate; }
    QLineEdit *keyEdit() const { return m_key; }
    QLineEdit *passwordEdit() const { return m_password; }
    QListWidget *trustedList() const { return m_trusted; }
    void forgetSelected();

private:
    void fillTrusted();

    ApiTrustStore *m_trust = nullptr;
    QComboBox *m_certificates;
    QLineEdit *m_certificate;
    QLineEdit *m_key;
    QLineEdit *m_password;
    QListWidget *m_trusted;
    bool m_passwordStored = false;
};

// The proxy of an environment or of all (Manage Environments).
class ApiProxyEditor : public QWidget
{
    Q_OBJECT

public:
    explicit ApiProxyEditor(bool global, QWidget *parent = nullptr);

    void setProxy(const ApiProxy &proxy);
    ApiProxy proxy() const; // passwordStored includes a typed password
    QString typedPassword() const;

    QComboBox *kindBox() const { return m_kind; }
    QLineEdit *hostEdit() const { return m_host; }
    QSpinBox *portBox() const { return m_port; }
    QLineEdit *userEdit() const { return m_user; }
    QLineEdit *passwordEdit() const { return m_password; }

private:
    void updateRows();

    QComboBox *m_kind;
    QLineEdit *m_host;
    QSpinBox *m_port;
    QLineEdit *m_user;
    QLineEdit *m_password;
    QFormLayout *m_form;
    bool m_passwordStored = false;
};

} // namespace wplus
