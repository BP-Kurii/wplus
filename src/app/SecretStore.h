#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace wplus {

// Where secrets (tokens, passwords, keys of the API menu) are kept. Keys are
// names such as "env/<environment id>/<variable>"; values are text.
class SecretStore
{
public:
    virtual ~SecretStore() = default;
    // Ready to read and write (the vault: unlocked).
    virtual bool isOpen() const = 0;
    virtual std::optional<QString> read(const QString &key) const = 0;
    virtual bool write(const QString &key, const QString &value) = 0;
    virtual bool remove(const QString &key) = 0;
    virtual QStringList keys() const = 0;
    QString lastError() const { return m_error; }

protected:
    mutable QString m_error;
};

// Only for this session: nothing is stored (when no other store can be used).
class MemorySecretStore : public SecretStore
{
public:
    bool isOpen() const override { return true; }
    std::optional<QString> read(const QString &key) const override;
    bool write(const QString &key, const QString &value) override;
    bool remove(const QString &key) override;
    QStringList keys() const override { return m_values.keys(); }

private:
    QMap<QString, QString> m_values;
};

// An own encrypted file. The key comes from a master password with Argon2id (salt and
// parameters in the file); all secrets are one XChaCha20-Poly1305 block (a new random
// nonce for every write; the header is authenticated too, so any change to the file is
// detected). Monocypher does the cryptography. The master password is never stored.
// Outside the class: GCC does not accept a nested struct with member initializers as a
// default argument of its own class ("could not convert '{}'").
struct VaultParameters
{
    quint32 blocks = 64 * 1024; // KiB of memory for Argon2id (64 MiB)
    quint32 passes = 3;
};

class VaultSecretStore : public SecretStore
{
public:
    using Parameters = VaultParameters;

    explicit VaultSecretStore(QString path, Parameters parameters = {});
    ~VaultSecretStore() override;

    bool exists() const;
    // A new, empty vault with this password (an existing file is replaced).
    bool create(const QString &password);
    // False with lastError() for a wrong password or a changed file.
    bool unlock(const QString &password);
    void lock(); // forgets the key and the secrets
    bool changePassword(const QString &password); // when unlocked: a new salt and key

    bool isOpen() const override { return m_open; }
    std::optional<QString> read(const QString &key) const override;
    bool write(const QString &key, const QString &value) override;
    bool remove(const QString &key) override;
    QStringList keys() const override;

    QString path() const { return m_path; }

private:
    bool save();
    QByteArray deriveKey(const QString &password, const QByteArray &salt, Parameters parameters) const;

    QString m_path;
    Parameters m_parameters;
    bool m_open = false;
    QByteArray m_key;  // 32 bytes while open
    QByteArray m_salt; // 16 bytes
    QMap<QString, QString> m_values;
};

// The system keychain: the Windows Credential Manager (entries "wplus:<key>"). Not
// available elsewhere yet (Linux Secret Service follows).
class KeychainSecretStore : public SecretStore
{
public:
    explicit KeychainSecretStore(QString prefix = QStringLiteral("wplus:"));
    static bool isAvailable();

    bool isOpen() const override { return isAvailable(); }
    std::optional<QString> read(const QString &key) const override;
    bool write(const QString &key, const QString &value) override;
    bool remove(const QString &key) override;
    QStringList keys() const override;

private:
    QString m_prefix;
};

} // namespace wplus
