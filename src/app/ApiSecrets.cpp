#include "ApiSecrets.h"
#include "UiColors.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace wplus {

ApiSecrets::ApiSecrets(QString vaultPath, QObject *parent)
    : QObject(parent)
    , m_vaultPath(std::move(vaultPath))
    , m_kind(defaultKind())
{
}

ApiSecrets::~ApiSecrets() = default;

ApiSecrets::Kind ApiSecrets::kindOf(const QString &key)
{
    if (key == QLatin1String("keychain") && isAvailable(Kind::Keychain))
        return Kind::Keychain;
    if (key == QLatin1String("vault"))
        return Kind::Vault;
    if (key == QLatin1String("session"))
        return Kind::Session;
    return defaultKind();
}

QString ApiSecrets::keyOf(Kind kind)
{
    switch (kind) {
    case Kind::Keychain:
        return QStringLiteral("keychain");
    case Kind::Vault:
        return QStringLiteral("vault");
    case Kind::Session:
        break;
    }
    return QStringLiteral("session");
}

ApiSecrets::Kind ApiSecrets::defaultKind()
{
    return isAvailable(Kind::Keychain) ? Kind::Keychain : Kind::Vault;
}

bool ApiSecrets::isAvailable(Kind kind)
{
    return kind != Kind::Keychain || KeychainSecretStore::isAvailable();
}

QString ApiSecrets::displayName(Kind kind)
{
    switch (kind) {
    case Kind::Keychain:
#ifdef Q_OS_WIN
        return tr("Windows Credential Manager");
#else
        return tr("System keychain");
#endif
    case Kind::Vault:
        return tr("Own encrypted vault (master password)");
    case Kind::Session:
        break;
    }
    return tr("Only for this session (not stored)");
}

void ApiSecrets::setKind(Kind kind)
{
    if (!isAvailable(kind))
        kind = defaultKind();
    if (kind == m_kind)
        return;
    m_kind = kind;
    emit kindChanged();
}

void ApiSecrets::setVaultParameters(VaultSecretStore::Parameters parameters)
{
    m_vaultParameters = parameters;
    m_vault.reset();
}

void ApiSecrets::setKeychainPrefix(const QString &prefix)
{
    m_keychainPrefix = prefix;
    m_keychain.reset();
}

SecretStore *ApiSecrets::storeOf(Kind kind)
{
    switch (kind) {
    case Kind::Keychain:
        if (!m_keychain)
            m_keychain = std::make_unique<KeychainSecretStore>(m_keychainPrefix);
        return m_keychain.get();
    case Kind::Vault:
        if (!m_vault)
            m_vault = std::make_unique<VaultSecretStore>(m_vaultPath, m_vaultParameters);
        return m_vault.get();
    case Kind::Session:
        break;
    }
    return &m_session;
}

SecretStore *ApiSecrets::current()
{
    return storeOf(m_kind);
}

bool ApiSecrets::isVaultUnlocked() const
{
    return m_vault && m_vault->isOpen();
}

void ApiSecrets::lock()
{
    if (m_vault)
        m_vault->lock();
}

std::optional<QString> ApiSecrets::ask(QWidget *parent, Prompt prompt, const QString &problem)
{
    if (m_prompt)
        return m_prompt(parent, prompt, problem);
    MasterPasswordDialog dialog(prompt, problem, parent);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.password();
}

SecretStore *ApiSecrets::openKind(Kind kind, QWidget *parent)
{
    m_error.clear();
    SecretStore *store = storeOf(kind);
    if (kind != Kind::Vault) {
        if (!store->isOpen())
            m_error = tr("The system keychain is not available.");
        return store->isOpen() ? store : nullptr;
    }
    auto *vault = static_cast<VaultSecretStore *>(store);
    if (vault->isOpen())
        return vault;
    if (!vault->exists()) {
        const std::optional<QString> password = ask(parent, Prompt::Create, {});
        if (!password) {
            m_error = tr("No master password was set.");
            return nullptr;
        }
        if (!vault->create(*password)) {
            m_error = vault->lastError();
            return nullptr;
        }
        return vault;
    }
    QString problem;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const std::optional<QString> password = ask(parent, Prompt::Unlock, problem);
        if (!password) {
            m_error = tr("The vault stays locked.");
            return nullptr;
        }
        if (vault->unlock(*password))
            return vault;
        problem = vault->lastError();
    }
    m_error = problem;
    return nullptr;
}

SecretStore *ApiSecrets::open(QWidget *parent)
{
    return openKind(m_kind, parent);
}

bool ApiSecrets::moveTo(Kind kind, QWidget *parent)
{
    if (!isAvailable(kind)) {
        m_error = tr("The system keychain is not available.");
        return false;
    }
    if (kind == m_kind)
        return true;
    SecretStore *from = openKind(m_kind, parent);
    if (!from)
        return false;
    SecretStore *to = openKind(kind, parent);
    if (!to)
        return false;
    const QStringList keys = from->keys();
    for (const QString &key : keys) {
        const std::optional<QString> value = from->read(key);
        if (value && !to->write(key, *value)) {
            m_error = to->lastError();
            return false;
        }
    }
    // Copied everywhere first: only then removed from the old place.
    for (const QString &key : keys)
        from->remove(key);
    m_kind = kind;
    emit kindChanged();
    return true;
}

bool ApiSecrets::changeMasterPassword(QWidget *parent)
{
    SecretStore *store = openKind(Kind::Vault, parent);
    if (!store)
        return false;
    const std::optional<QString> password = ask(parent, Prompt::NewPassword, {});
    if (!password) {
        m_error.clear(); // cancelled: nothing changed
        return false;
    }
    if (!m_vault->changePassword(*password)) {
        m_error = m_vault->lastError();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- dialog

MasterPasswordDialog::MasterPasswordDialog(ApiSecrets::Prompt prompt, const QString &problem, QWidget *parent)
    : QDialog(parent)
    , m_twice(prompt != ApiSecrets::Prompt::Unlock)
    , m_password(new QLineEdit(this))
    , m_problem(new QLabel(this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
{
    setObjectName(QStringLiteral("masterPasswordDialog"));
    setWindowTitle(prompt == ApiSecrets::Prompt::Unlock ? tr("Unlock API Secrets") : tr("Master Password for API Secrets"));
    m_password->setObjectName(QStringLiteral("masterPassword"));
    m_password->setEchoMode(QLineEdit::Password);
    auto *layout = new QVBoxLayout(this);
    QString text;
    switch (prompt) {
    case ApiSecrets::Prompt::Unlock:
        text = tr("The secrets of the API menu (tokens, passwords) are encrypted. Enter the master password.");
        break;
    case ApiSecrets::Prompt::Create:
        text = tr("Choose a master password. It encrypts the secrets of the API menu (tokens, passwords) and is "
                  "asked once per session.");
        break;
    case ApiSecrets::Prompt::NewPassword:
        text = tr("Choose the new master password. The secrets are encrypted again with it.");
        break;
    }
    auto *intro = new QLabel(text, this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto *form = new QFormLayout;
    form->addRow(tr("&Master password:"), m_password);
    if (m_twice) {
        m_repeat = new QLineEdit(this);
        m_repeat->setObjectName(QStringLiteral("masterPasswordRepeat"));
        m_repeat->setEchoMode(QLineEdit::Password);
        form->addRow(tr("&Repeat:"), m_repeat);
        connect(m_repeat, &QLineEdit::textChanged, this, &MasterPasswordDialog::check);
    }
    layout->addLayout(form);
    if (m_twice) {
        auto *warning = new QLabel(tr("The password is not stored anywhere. If you forget it, the secrets are lost "
                                      "and have to be entered again."),
                                   this);
        warning->setObjectName(QStringLiteral("masterPasswordWarning"));
        warning->setWordWrap(true);
        warning->setStyleSheet(QStringLiteral("font-weight: bold;"));
        layout->addWidget(warning);
    }
    m_problem->setObjectName(QStringLiteral("masterPasswordProblem"));
    m_problem->setStyleSheet(errorStyle(m_problem));
    m_problem->setWordWrap(true);
    m_problem->setText(problem);
    layout->addWidget(m_problem);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_password, &QLineEdit::textChanged, this, &MasterPasswordDialog::check);
    check();
    m_problem->setText(problem); // check() clears it
    resize(440, sizeHint().height());
}

QString MasterPasswordDialog::password() const
{
    return m_password->text();
}

void MasterPasswordDialog::check()
{
    bool ok = !m_password->text().isEmpty();
    QString problem;
    if (m_twice && ok) {
        if (m_password->text().size() < 8)
            problem = tr("Use at least 8 characters.");
        else if (m_repeat->text() != m_password->text())
            problem = m_repeat->text().isEmpty() ? QString() : tr("The two passwords differ.");
        ok = problem.isEmpty() && m_repeat->text() == m_password->text();
    }
    m_problem->setText(problem);
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
}

// ---------------------------------------------------------------- changes

namespace Api {

bool applySecretChanges(SecretStore *store, const QString &prefix, const SecretChanges &changes, QString *error)
{
    const auto fail = [&] {
        if (error)
            *error = store->lastError();
        return false;
    };
    // Renamed values are read first: a rename can take the old name of another one.
    std::vector<std::pair<QString, QString>> moved;
    for (const auto &[from, to] : changes.rename)
        if (const std::optional<QString> value = store->read(prefix + from))
            moved.emplace_back(to, *value);
    QStringList gone = changes.remove;
    for (const auto &[from, to] : changes.rename)
        gone << from;
    for (const QString &name : gone) {
        bool stillUsed = changes.write.contains(name);
        for (const auto &[to, value] : moved)
            stillUsed = stillUsed || to == name;
        if (!stillUsed && !store->remove(prefix + name))
            return fail();
    }
    for (const auto &[to, value] : moved)
        if (!store->write(prefix + to, value))
            return fail();
    for (auto it = changes.write.cbegin(); it != changes.write.cend(); ++it)
        if (!store->write(prefix + it.key(), it.value()))
            return fail();
    return true;
}

bool removeSecretScope(SecretStore *store, const QString &prefix, QString *error)
{
    for (const QString &key : store->keys()) {
        if (key.startsWith(prefix) && !store->remove(key)) {
            if (error)
                *error = store->lastError();
            return false;
        }
    }
    return true;
}

} // namespace Api

} // namespace wplus
