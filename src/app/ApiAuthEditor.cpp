#include "ApiAuthEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace wplus {

ApiAuthEditor::ApiAuthEditor(QWidget *parent)
    : QWidget(parent)
    , m_kind(new QComboBox(this))
    , m_grant(new QComboBox(this))
    , m_keyInQuery(new QCheckBox(tr("Send as a &query parameter instead of a header"), this))
    , m_secretInBody(new QCheckBox(tr("Send the client credentials in the &body (instead of a Basic header)"), this))
    , m_forget(new QPushButton(tr("&Forget Stored Token"), this))
    , m_note(new QLabel(this))
    , m_form(new QFormLayout)
{
    m_kind->setObjectName(QStringLiteral("authKind"));
    m_kind->addItem(tr("Inherit from the group"), int(ApiAuth::Kind::Inherit));
    m_kind->addItem(tr("No authentication"), int(ApiAuth::Kind::None));
    m_kind->addItem(tr("Basic (user and password)"), int(ApiAuth::Kind::Basic));
    m_kind->addItem(tr("Bearer token"), int(ApiAuth::Kind::Bearer));
    m_kind->addItem(tr("API key"), int(ApiAuth::Kind::ApiKey));
    m_kind->addItem(tr("OAuth 2.0"), int(ApiAuth::Kind::OAuth2));
    m_grant->setObjectName(QStringLiteral("authGrant"));
    m_grant->addItem(tr("Client credentials"), int(ApiAuth::Grant::ClientCredentials));
    m_grant->addItem(tr("Authorization code (browser, PKCE)"), int(ApiAuth::Grant::AuthorizationCode));
    m_grant->addItem(tr("Password"), int(ApiAuth::Grant::Password));
    m_keyInQuery->setObjectName(QStringLiteral("authKeyInQuery"));
    m_secretInBody->setObjectName(QStringLiteral("authSecretInBody"));
    m_forget->setObjectName(QStringLiteral("authForgetToken"));
    m_note->setWordWrap(true);

    const auto add = [this](const QString &name, bool secret) {
        auto *edit = new QLineEdit(this);
        edit->setObjectName(QStringLiteral("auth_") + name);
        if (secret)
            edit->setEchoMode(QLineEdit::Password);
        m_fields.insert(name, edit);
        return edit;
    };
    m_form->addRow(tr("&Type:"), m_kind);
    m_form->addRow(tr("&Grant:"), m_grant);
    m_form->addRow(tr("&Authorization URL:"), add(QStringLiteral("authorizationUrl"), false));
    m_form->addRow(tr("To&ken URL:"), add(QStringLiteral("tokenUrl"), false));
    m_form->addRow(tr("&Client ID:"), add(QStringLiteral("clientId"), false));
    m_form->addRow(tr("Client &secret:"), add(QStringLiteral("clientSecret"), true));
    m_form->addRow(tr("S&cope:"), add(QStringLiteral("scope"), false));
    m_form->addRow(tr("&Redirect URI:"), add(QStringLiteral("redirectUri"), false));
    m_form->addRow(tr("&User:"), add(QStringLiteral("user"), false));
    m_form->addRow(tr("&Password:"), add(QStringLiteral("password"), true));
    m_form->addRow(tr("&Token:"), add(QStringLiteral("token"), true));
    m_form->addRow(tr("Key &name:"), add(QStringLiteral("keyName"), false));
    m_form->addRow(tr("Key &value:"), add(QStringLiteral("keyValue"), true));
    m_form->addRow(QString(), m_keyInQuery);
    m_form->addRow(QString(), m_secretInBody);
    m_form->addRow(QString(), m_forget);
    m_fields.value(QStringLiteral("tokenUrl"))->setPlaceholderText(QStringLiteral("https://login.example.org/oauth2/token"));
    m_fields.value(QStringLiteral("authorizationUrl"))->setPlaceholderText(QStringLiteral("https://login.example.org/oauth2/authorize"));
    m_fields.value(QStringLiteral("redirectUri"))
        ->setToolTip(tr("A loopback address w+ listens on while you sign in; register it at the provider. Port 0 picks a "
                        "free port."));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(m_form);
    layout->addWidget(m_note);
    layout->addStretch();
    connect(m_kind, &QComboBox::currentIndexChanged, this, &ApiAuthEditor::updateRows);
    connect(m_grant, &QComboBox::currentIndexChanged, this, &ApiAuthEditor::updateRows);
    connect(m_forget, &QPushButton::clicked, this, &ApiAuthEditor::forgetTokenRequested);
    updateRows();
}

void ApiAuthEditor::setAuth(const ApiAuth &auth, const QMap<QString, QString> &pending, bool topLevel)
{
    m_topLevel = topLevel;
    m_kind->setItemText(0, topLevel ? tr("Inherit (none at the top level)") : tr("Inherit from the group"));
    m_kind->setCurrentIndex(m_kind->findData(int(auth.kind)));
    m_grant->setCurrentIndex(m_grant->findData(int(auth.grant)));
    m_keyInQuery->setChecked(auth.keyInQuery);
    m_secretInBody->setChecked(auth.clientSecretInBody);
    for (auto it = m_fields.cbegin(); it != m_fields.cend(); ++it) {
        const bool secret = ApiAuth::secretFields().contains(it.key());
        if (!secret)
            continue;
        it.value()->clear();
        QString placeholder;
        if (pending.contains(it.key()))
            placeholder = tr("(changed)");
        else if (auth.storedSecrets.contains(it.key()))
            placeholder = tr("(stored)");
        else if (it.key() == QLatin1String("clientSecret"))
            placeholder = tr("(optional with PKCE)");
        it.value()->setPlaceholderText(placeholder);
    }
    m_fields.value(QStringLiteral("user"))->setText(auth.user);
    m_fields.value(QStringLiteral("keyName"))->setText(auth.keyName);
    m_fields.value(QStringLiteral("tokenUrl"))->setText(auth.tokenUrl);
    m_fields.value(QStringLiteral("authorizationUrl"))->setText(auth.authorizationUrl);
    m_fields.value(QStringLiteral("clientId"))->setText(auth.clientId);
    m_fields.value(QStringLiteral("scope"))->setText(auth.scope);
    m_fields.value(QStringLiteral("redirectUri"))->setText(auth.redirectUri);
    m_stored = auth.storedSecrets;
    for (auto it = pending.cbegin(); it != pending.cend(); ++it)
        if (!m_stored.contains(it.key()))
            m_stored << it.key();
    updateRows();
}

ApiAuth ApiAuthEditor::auth() const
{
    ApiAuth a;
    a.kind = ApiAuth::Kind(m_kind->currentData().toInt());
    a.grant = ApiAuth::Grant(m_grant->currentData().toInt());
    a.keyInQuery = m_keyInQuery->isChecked();
    a.clientSecretInBody = m_secretInBody->isChecked();
    a.user = m_fields.value(QStringLiteral("user"))->text().trimmed();
    a.keyName = m_fields.value(QStringLiteral("keyName"))->text().trimmed();
    a.tokenUrl = m_fields.value(QStringLiteral("tokenUrl"))->text().trimmed();
    a.authorizationUrl = m_fields.value(QStringLiteral("authorizationUrl"))->text().trimmed();
    a.clientId = m_fields.value(QStringLiteral("clientId"))->text().trimmed();
    a.scope = m_fields.value(QStringLiteral("scope"))->text().trimmed();
    a.redirectUri = m_fields.value(QStringLiteral("redirectUri"))->text().trimmed();
    QStringList stored = m_stored;
    for (const QString &field : typedSecrets().keys())
        if (!stored.contains(field))
            stored << field;
    for (const QString &field : a.usedSecrets())
        if (stored.contains(field))
            a.storedSecrets << field;
    return a;
}

QMap<QString, QString> ApiAuthEditor::typedSecrets() const
{
    QMap<QString, QString> typed;
    for (const QString &field : ApiAuth::secretFields())
        if (const QString text = m_fields.value(field)->text(); !text.isEmpty())
            typed.insert(field, text);
    return typed;
}

void ApiAuthEditor::updateRows()
{
    const auto kind = ApiAuth::Kind(m_kind->currentData().toInt());
    const auto grant = ApiAuth::Grant(m_grant->currentData().toInt());
    const bool oauth = kind == ApiAuth::Kind::OAuth2;
    const bool code = oauth && grant == ApiAuth::Grant::AuthorizationCode;
    const bool passwordGrant = oauth && grant == ApiAuth::Grant::Password;
    const auto show = [this](QWidget *field, bool visible) { m_form->setRowVisible(field, visible); };
    show(m_grant, oauth);
    show(m_fields.value(QStringLiteral("authorizationUrl")), code);
    for (const char *name : {"tokenUrl", "clientId", "clientSecret", "scope"})
        show(m_fields.value(QLatin1String(name)), oauth);
    show(m_fields.value(QStringLiteral("redirectUri")), code);
    show(m_fields.value(QStringLiteral("user")), kind == ApiAuth::Kind::Basic || passwordGrant);
    show(m_fields.value(QStringLiteral("password")), kind == ApiAuth::Kind::Basic || passwordGrant);
    show(m_fields.value(QStringLiteral("token")), kind == ApiAuth::Kind::Bearer);
    show(m_fields.value(QStringLiteral("keyName")), kind == ApiAuth::Kind::ApiKey);
    show(m_fields.value(QStringLiteral("keyValue")), kind == ApiAuth::Kind::ApiKey);
    show(m_keyInQuery, kind == ApiAuth::Kind::ApiKey);
    show(m_secretInBody, oauth);
    show(m_forget, oauth);
    QString note;
    switch (kind) {
    case ApiAuth::Kind::Inherit:
        note = m_topLevel ? tr("No authentication: there is no group above.")
                          : tr("The authentication of the nearest group that sets one is used.");
        break;
    case ApiAuth::Kind::OAuth2:
        note = tr("w+ gets the access token, keeps it in the secret storage with its expiry and refreshes it. A header "
                  "Authorization set under Headers wins.");
        break;
    case ApiAuth::Kind::None:
        break;
    default:
        note = tr("Secret values go to the secret storage, never into the API file. Fields may hold {{variables}}. A "
                  "header of the same name set under Headers wins.");
        break;
    }
    m_note->setText(note);
}

namespace Api {

QStringList validateAuth(const ApiAuth &a)
{
    QStringList problems;
    const auto isUrl = [](const QString &text) {
        return text.startsWith(QLatin1String("{{")) || text.startsWith(QLatin1String("http://"))
               || text.startsWith(QLatin1String("https://"));
    };
    switch (a.kind) {
    case ApiAuth::Kind::ApiKey:
        if (a.keyName.trimmed().isEmpty())
            problems << ApiAuthEditor::tr("The API key needs a name (header or query parameter).");
        break;
    case ApiAuth::Kind::OAuth2:
        if (!isUrl(a.tokenUrl))
            problems << ApiAuthEditor::tr("OAuth 2.0 needs a token URL (http:// or https://).");
        if (a.clientId.isEmpty())
            problems << ApiAuthEditor::tr("OAuth 2.0 needs a client ID.");
        if (a.grant == ApiAuth::Grant::AuthorizationCode) {
            if (!isUrl(a.authorizationUrl))
                problems << ApiAuthEditor::tr("The authorization code grant needs an authorization URL.");
            const QUrl redirect(a.redirectUri);
            if (redirect.scheme() != QLatin1String("http")
                || (redirect.host() != QLatin1String("127.0.0.1") && redirect.host() != QLatin1String("localhost")))
                problems << ApiAuthEditor::tr("The redirect URI must be a loopback address such as http://127.0.0.1:8400/callback.");
        }
        break;
    default:
        break;
    }
    return problems;
}

} // namespace Api

} // namespace wplus
