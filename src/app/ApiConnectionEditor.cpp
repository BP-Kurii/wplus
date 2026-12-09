#include "ApiConnectionEditor.h"

#include "ApiConnection.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace wplus {

ApiConnectionEditor::ApiConnectionEditor(QWidget *parent)
    : QWidget(parent)
    , m_certificates(new QComboBox(this))
    , m_certificate(new QLineEdit(this))
    , m_key(new QLineEdit(this))
    , m_password(new QLineEdit(this))
    , m_trusted(new QListWidget(this))
{
    m_certificates->setObjectName(QStringLiteral("connectionCertificates"));
    m_certificate->setObjectName(QStringLiteral("connectionClientCertificate"));
    m_key->setObjectName(QStringLiteral("connectionClientKey"));
    m_password->setObjectName(QStringLiteral("connectionClientPassword"));
    m_trusted->setObjectName(QStringLiteral("connectionTrusted"));
    m_certificates->addItem(tr("Inherit from the group"), int(ApiConnection::Certificates::Inherit));
    m_certificates->addItem(tr("Verify (valid certificates only)"), int(ApiConnection::Certificates::Verify));
    m_certificates->addItem(tr("Accept a self-signed certificate (remember the first one)"),
                            int(ApiConnection::Certificates::TrustFirst));
    m_certificates->setToolTip(tr("For servers with an own (self-signed) certificate: it is accepted the first time and "
                                  "remembered; a different certificate later is refused."));
    m_password->setEchoMode(QLineEdit::Password);
    m_key->setPlaceholderText(tr("(only for a PEM certificate)"));

    auto *server = new QGroupBox(tr("Server certificate"), this);
    auto *serverForm = new QFormLayout(server);
    serverForm->addRow(tr("&Check:"), m_certificates);

    auto *client = new QGroupBox(tr("Client certificate"), this);
    auto *clientForm = new QFormLayout(client);
    const auto fileRow = [this](QLineEdit *edit, const QString &title, const QString &filter, const char *name) {
        auto *row = new QHBoxLayout;
        auto *browse = new QPushButton(tr("Browse..."), this);
        browse->setObjectName(QString::fromLatin1(name));
        row->addWidget(edit, 1);
        row->addWidget(browse);
        connect(browse, &QPushButton::clicked, this, [this, edit, title, filter] {
            const QString path = QFileDialog::getOpenFileName(this, title, edit->text(), filter);
            if (!path.isEmpty())
                edit->setText(path);
        });
        return row;
    };
    // A row of edit and button is a layout: its label needs the edit as buddy, or the "&"
    // would show instead of a shortcut.
    const auto label = [client](const QString &text, QWidget *buddy) {
        auto *l = new QLabel(text, client);
        l->setBuddy(buddy);
        return l;
    };
    clientForm->addRow(label(tr("C&ertificate:"), m_certificate),
                       fileRow(m_certificate, tr("Client Certificate"),
                               tr("Certificates (*.p12 *.pfx *.pem *.crt *.cer);;All files (*)"), "browseClientCertificate"));
    clientForm->addRow(label(tr("&Key:"), m_key),
                       fileRow(m_key, tr("Private Key"), tr("Keys (*.pem *.key);;All files (*)"), "browseClientKey"));
    clientForm->addRow(tr("&Password:"), m_password);
    auto *clientNote = new QLabel(tr("A .p12/.pfx file holds the key; a PEM certificate needs its key file. The password "
                                     "goes to the secret storage. Empty: inherited from the group."),
                                  client);
    clientNote->setWordWrap(true);
    clientForm->addRow(clientNote);

    auto *trusted = new QGroupBox(tr("Remembered certificates"), this);
    auto *trustedLayout = new QVBoxLayout(trusted);
    trustedLayout->addWidget(m_trusted, 1);
    auto *forget = new QPushButton(tr("&Forget"), this);
    forget->setObjectName(QStringLiteral("connectionForget"));
    forget->setToolTip(tr("The next connection accepts the certificate the server shows then."));
    auto *forgetRow = new QHBoxLayout;
    forgetRow->addWidget(forget);
    forgetRow->addStretch();
    trustedLayout->addLayout(forgetRow);
    connect(forget, &QPushButton::clicked, this, &ApiConnectionEditor::forgetSelected);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(server);
    layout->addWidget(client);
    layout->addWidget(trusted, 1);
}

void ApiConnectionEditor::setTrustStore(ApiTrustStore *trust)
{
    m_trust = trust;
    fillTrusted();
}

void ApiConnectionEditor::fillTrusted()
{
    m_trusted->clear();
    if (!m_trust)
        return;
    const QHash<QString, QString> pins = m_trust->all();
    QStringList endpoints = pins.keys();
    endpoints.sort();
    for (const QString &endpoint : endpoints) {
        // The fingerprint as usually shown: AB:CD:...
        QString fingerprint;
        for (qsizetype i = 0; i < pins.value(endpoint).size(); i += 2)
            fingerprint += (i ? QStringLiteral(":") : QString()) + pins.value(endpoint).mid(i, 2).toUpper();
        auto *item = new QListWidgetItem(QStringLiteral("%1   %2").arg(endpoint, fingerprint.left(23) + QChar(0x2026)), m_trusted);
        item->setData(Qt::UserRole, endpoint);
        item->setToolTip(tr("SHA-256: %1").arg(fingerprint));
    }
}

void ApiConnectionEditor::forgetSelected()
{
    if (!m_trust || !m_trusted->currentItem())
        return;
    m_trust->forget(m_trusted->currentItem()->data(Qt::UserRole).toString());
    fillTrusted();
}

void ApiConnectionEditor::setConnection(const ApiConnection &c, bool passwordPending, bool topLevel)
{
    m_certificates->setItemText(0, topLevel ? tr("Inherit (verify at the top level)") : tr("Inherit from the group"));
    m_certificates->setCurrentIndex(m_certificates->findData(int(c.certificates)));
    m_certificate->setText(c.clientCertificate);
    m_key->setText(c.clientKey);
    m_password->clear();
    m_passwordStored = c.passwordStored || passwordPending;
    m_password->setPlaceholderText(passwordPending ? tr("(changed)") : c.passwordStored ? tr("(stored)") : QString());
    fillTrusted();
}

ApiConnection ApiConnectionEditor::connection() const
{
    ApiConnection c;
    c.certificates = ApiConnection::Certificates(m_certificates->currentData().toInt());
    c.clientCertificate = m_certificate->text().trimmed();
    c.clientKey = c.clientCertificate.isEmpty() ? QString() : m_key->text().trimmed();
    c.passwordStored = !c.clientCertificate.isEmpty() && (m_passwordStored || !m_password->text().isEmpty());
    return c;
}

QString ApiConnectionEditor::typedPassword() const
{
    return m_password->text();
}

// ---------------------------------------------------------------- proxy

ApiProxyEditor::ApiProxyEditor(bool global, QWidget *parent)
    : QWidget(parent)
    , m_kind(new QComboBox(this))
    , m_host(new QLineEdit(this))
    , m_port(new QSpinBox(this))
    , m_user(new QLineEdit(this))
    , m_password(new QLineEdit(this))
    , m_form(new QFormLayout(this))
{
    m_kind->setObjectName(QStringLiteral("proxyKind"));
    m_host->setObjectName(QStringLiteral("proxyHost"));
    m_port->setObjectName(QStringLiteral("proxyPort"));
    m_user->setObjectName(QStringLiteral("proxyUser"));
    m_password->setObjectName(QStringLiteral("proxyPassword"));
    if (!global)
        m_kind->addItem(tr("As for all environments"), int(ApiProxy::Kind::Inherit));
    m_kind->addItem(tr("System settings"), int(ApiProxy::Kind::System));
    m_kind->addItem(tr("No proxy"), int(ApiProxy::Kind::None));
    m_kind->addItem(tr("HTTP proxy"), int(ApiProxy::Kind::Http));
    m_kind->addItem(tr("SOCKS5 proxy"), int(ApiProxy::Kind::Socks5));
    m_port->setRange(1, 65535);
    m_port->setValue(8080);
    m_password->setEchoMode(QLineEdit::Password);
    m_form->setContentsMargins(0, 0, 0, 0);
    m_form->addRow(tr("Pro&xy:"), m_kind);
    m_form->addRow(tr("&Host:"), m_host);
    m_form->addRow(tr("P&ort:"), m_port);
    m_form->addRow(tr("&User:"), m_user);
    m_form->addRow(tr("Pass&word:"), m_password);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &ApiProxyEditor::updateRows);
    updateRows();
}

void ApiProxyEditor::setProxy(const ApiProxy &p)
{
    int index = m_kind->findData(int(p.kind));
    if (index < 0)
        index = m_kind->findData(int(ApiProxy::Kind::System)); // the global one: Inherit means the system's
    m_kind->setCurrentIndex(index);
    m_host->setText(p.host);
    m_port->setValue(p.port);
    m_user->setText(p.user);
    m_password->clear();
    m_passwordStored = p.passwordStored;
    m_password->setPlaceholderText(p.passwordStored ? tr("(stored)") : QString());
    updateRows();
}

ApiProxy ApiProxyEditor::proxy() const
{
    ApiProxy p;
    p.kind = ApiProxy::Kind(m_kind->currentData().toInt());
    const bool manual = p.kind == ApiProxy::Kind::Http || p.kind == ApiProxy::Kind::Socks5;
    if (manual) {
        p.host = m_host->text().trimmed();
        p.port = m_port->value();
        p.user = m_user->text().trimmed();
        p.passwordStored = m_passwordStored || !m_password->text().isEmpty();
    }
    return p;
}

QString ApiProxyEditor::typedPassword() const
{
    return m_password->text();
}

void ApiProxyEditor::updateRows()
{
    const auto kind = ApiProxy::Kind(m_kind->currentData().toInt());
    const bool manual = kind == ApiProxy::Kind::Http || kind == ApiProxy::Kind::Socks5;
    for (QWidget *w : std::initializer_list<QWidget *>{m_host, m_port, m_user, m_password})
        m_form->setRowVisible(w, manual);
}

} // namespace wplus
