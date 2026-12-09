#pragma once

#include "SecretStore.h"

#include <QDialog>
#include <QMap>
#include <QObject>

#include <functional>
#include <memory>
#include <optional>

class QLabel;
class QLineEdit;
class QDialogButtonBox;

namespace wplus {

// The secret storage of the API menu: which kind is used (a setting),
// opening it when a secret is needed (the master password of the vault is asked once per
// session), moving the secrets when the kind changes.
class ApiSecrets : public QObject
{
    Q_OBJECT

public:
    enum class Kind { Keychain, Vault, Session };
    enum class Prompt { Create, Unlock, NewPassword };
    // Asks for a password; nullopt: cancelled. `problem` is the error of the last attempt.
    using PasswordPrompt = std::function<std::optional<QString>(QWidget *parent, Prompt prompt, const QString &problem)>;

    explicit ApiSecrets(QString vaultPath, QObject *parent = nullptr);
    ~ApiSecrets() override;

    // Settings values: "keychain", "vault", "session"; "" is the default of the platform.
    static Kind kindOf(const QString &key);
    static QString keyOf(Kind kind);
    static Kind defaultKind();
    static bool isAvailable(Kind kind);
    static QString displayName(Kind kind);

    Kind kind() const { return m_kind; }
    // Without moving anything (at start, from the settings).
    void setKind(Kind kind);
    // The store of the current kind, ready to use: the vault is created or unlocked first
    // (asking for the master password). Null when cancelled or failing (lastError()).
    SecretStore *open(QWidget *parent);
    // The current store as it is (maybe locked): for reading without asking.
    SecretStore *current();
    bool isVaultUnlocked() const;
    void lock(); // the vault forgets its key; the next use asks again
    // Moves all secrets to another kind and uses it from then on.
    bool moveTo(Kind kind, QWidget *parent);
    bool changeMasterPassword(QWidget *parent);
    QString lastError() const { return m_error; }

    // For tests: no dialogs, small Argon2id parameters, another keychain prefix.
    void setPasswordPrompt(PasswordPrompt prompt) { m_prompt = std::move(prompt); }
    void setVaultParameters(VaultSecretStore::Parameters parameters);
    void setKeychainPrefix(const QString &prefix);

signals:
    void kindChanged();

private:
    SecretStore *storeOf(Kind kind);
    SecretStore *openKind(Kind kind, QWidget *parent);
    std::optional<QString> ask(QWidget *parent, Prompt prompt, const QString &problem);

    QString m_vaultPath;
    Kind m_kind;
    VaultSecretStore::Parameters m_vaultParameters;
    QString m_keychainPrefix = QStringLiteral("wplus:");
    std::unique_ptr<VaultSecretStore> m_vault;
    std::unique_ptr<KeychainSecretStore> m_keychain;
    MemorySecretStore m_session;
    PasswordPrompt m_prompt;
    QString m_error;
};

// Asks for the master password of the vault; when creating it (or a new one) twice, with
// the warning that a forgotten password loses the secrets.
class MasterPasswordDialog : public QDialog
{
    Q_OBJECT

public:
    MasterPasswordDialog(ApiSecrets::Prompt prompt, const QString &problem, QWidget *parent = nullptr);
    QString password() const;
    QLineEdit *passwordEdit() const { return m_password; }
    QLineEdit *repeatEdit() const { return m_repeat; }

private:
    void check();

    bool m_twice;
    QLineEdit *m_password;
    QLineEdit *m_repeat = nullptr;
    QLabel *m_problem;
    QDialogButtonBox *m_buttons;
};

// Edits of secret variables in a dialog, applied to the store on OK. Names are relative
// to the scope (`prefix`).
struct SecretChanges
{
    QMap<QString, QString> write;                  // name -> new value
    std::vector<std::pair<QString, QString>> rename; // old name -> new name (value unchanged)
    QStringList remove;
    bool isEmpty() const { return write.isEmpty() && rename.empty() && remove.isEmpty(); }
};

namespace Api {
bool applySecretChanges(SecretStore *store, const QString &prefix, const SecretChanges &changes, QString *error = nullptr);
// Removes every secret of a scope (a deleted environment or group).
bool removeSecretScope(SecretStore *store, const QString &prefix, QString *error = nullptr);
} // namespace Api

} // namespace wplus
