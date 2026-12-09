#include "SecretStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QtEndian>

#include <monocypher.h>

#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>
#endif

namespace wplus {

namespace {

class SecretText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::SecretStore)
};

// File: magic (8) | blocks (4) | passes (4) | salt (16) | nonce (24) | mac (16) | cipher text.
// The first 32 bytes are the header; it is the additional data of the encryption.
const QByteArray kMagic("WPVAULT1", 8);
constexpr int kHeaderSize = 8 + 4 + 4 + 16;
constexpr int kSaltSize = 16;
constexpr int kNonceSize = 24;
constexpr int kMacSize = 16;
constexpr int kKeySize = 32;

QByteArray randomBytes(int size)
{
    QByteArray bytes(size, Qt::Uninitialized);
    // QRandomGenerator::system() reads the operating system's cryptographic generator.
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), size / 4);
    return bytes;
}

void wipe(QByteArray &bytes)
{
    if (!bytes.isEmpty())
        crypto_wipe(bytes.data(), size_t(bytes.size()));
    bytes.clear();
}

void wipe(QString &text)
{
    if (!text.isEmpty())
        crypto_wipe(text.data(), size_t(text.size()) * sizeof(QChar));
    text.clear();
}

} // namespace

// ---------------------------------------------------------------- memory

std::optional<QString> MemorySecretStore::read(const QString &key) const
{
    if (!m_values.contains(key))
        return std::nullopt;
    return m_values.value(key);
}

bool MemorySecretStore::write(const QString &key, const QString &value)
{
    m_values.insert(key, value);
    return true;
}

bool MemorySecretStore::remove(const QString &key)
{
    m_values.remove(key);
    return true;
}

// ---------------------------------------------------------------- vault

VaultSecretStore::VaultSecretStore(QString path, Parameters parameters)
    : m_path(std::move(path))
    , m_parameters(parameters)
{
}

VaultSecretStore::~VaultSecretStore()
{
    lock();
}

bool VaultSecretStore::exists() const
{
    return QFileInfo::exists(m_path);
}

QByteArray VaultSecretStore::deriveKey(const QString &password, const QByteArray &salt, Parameters parameters) const
{
    QByteArray pass = password.toUtf8();
    std::vector<quint8> workArea(size_t(parameters.blocks) * 1024);
    crypto_argon2_config config{};
    config.algorithm = CRYPTO_ARGON2_ID;
    config.nb_blocks = parameters.blocks;
    config.nb_passes = parameters.passes;
    config.nb_lanes = 1;
    crypto_argon2_inputs inputs{};
    inputs.pass = reinterpret_cast<const quint8 *>(pass.constData());
    inputs.pass_size = quint32(pass.size());
    inputs.salt = reinterpret_cast<const quint8 *>(salt.constData());
    inputs.salt_size = quint32(salt.size());
    QByteArray key(kKeySize, Qt::Uninitialized);
    crypto_argon2(reinterpret_cast<quint8 *>(key.data()), kKeySize, workArea.data(), config, inputs, crypto_argon2_no_extras);
    crypto_wipe(workArea.data(), workArea.size());
    wipe(pass);
    return key;
}

bool VaultSecretStore::create(const QString &password)
{
    lock();
    if (password.isEmpty()) {
        m_error = SecretText::tr("The master password must not be empty.");
        return false;
    }
    m_salt = randomBytes(kSaltSize);
    m_key = deriveKey(password, m_salt, m_parameters);
    m_open = true;
    if (!save()) {
        lock();
        return false;
    }
    return true;
}

bool VaultSecretStore::unlock(const QString &password)
{
    lock();
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_error = SecretText::tr("The vault cannot be read: %1").arg(file.errorString());
        return false;
    }
    const QByteArray data = file.readAll();
    if (data.size() < kHeaderSize + kNonceSize + kMacSize || !data.startsWith(kMagic)) {
        m_error = SecretText::tr("The file is no vault of w+.");
        return false;
    }
    Parameters parameters;
    parameters.blocks = qFromLittleEndian<quint32>(data.constData() + 8);
    parameters.passes = qFromLittleEndian<quint32>(data.constData() + 12);
    if (parameters.blocks < 8 || parameters.blocks > 4 * 1024 * 1024 || parameters.passes < 1 || parameters.passes > 64) {
        m_error = SecretText::tr("The file is no vault of w+.");
        return false;
    }
    const QByteArray header = data.left(kHeaderSize);
    const QByteArray salt = data.mid(16, kSaltSize);
    const QByteArray nonce = data.mid(kHeaderSize, kNonceSize);
    const QByteArray mac = data.mid(kHeaderSize + kNonceSize, kMacSize);
    const QByteArray cipher = data.mid(kHeaderSize + kNonceSize + kMacSize);
    QByteArray key = deriveKey(password, salt, parameters);
    QByteArray plain(cipher.size(), Qt::Uninitialized);
    const int failed = crypto_aead_unlock(reinterpret_cast<quint8 *>(plain.data()), reinterpret_cast<const quint8 *>(mac.constData()),
                                          reinterpret_cast<const quint8 *>(key.constData()),
                                          reinterpret_cast<const quint8 *>(nonce.constData()),
                                          reinterpret_cast<const quint8 *>(header.constData()), size_t(header.size()),
                                          reinterpret_cast<const quint8 *>(cipher.constData()), size_t(cipher.size()));
    if (failed) {
        wipe(key);
        // Authenticated encryption cannot tell a wrong password from a changed file.
        m_error = SecretText::tr("The master password is wrong, or the vault file was changed.");
        return false;
    }
    const QJsonObject values = QJsonDocument::fromJson(plain).object();
    wipe(plain);
    m_values.clear();
    for (auto it = values.begin(); it != values.end(); ++it)
        m_values.insert(it.key(), it.value().toString());
    m_key = key;
    m_salt = salt;
    m_parameters = parameters;
    m_open = true;
    return true;
}

void VaultSecretStore::lock()
{
    wipe(m_key);
    for (auto it = m_values.begin(); it != m_values.end(); ++it)
        wipe(it.value());
    m_values.clear();
    m_open = false;
}

bool VaultSecretStore::changePassword(const QString &password)
{
    if (!m_open) {
        m_error = SecretText::tr("The vault is locked.");
        return false;
    }
    if (password.isEmpty()) {
        m_error = SecretText::tr("The master password must not be empty.");
        return false;
    }
    wipe(m_key);
    m_salt = randomBytes(kSaltSize);
    m_key = deriveKey(password, m_salt, m_parameters);
    return save();
}

bool VaultSecretStore::save()
{
    QJsonObject values;
    for (auto it = m_values.cbegin(); it != m_values.cend(); ++it)
        values.insert(it.key(), it.value());
    QByteArray plain = QJsonDocument(values).toJson(QJsonDocument::Compact);
    QByteArray header = kMagic;
    header.resize(kHeaderSize);
    qToLittleEndian<quint32>(m_parameters.blocks, header.data() + 8);
    qToLittleEndian<quint32>(m_parameters.passes, header.data() + 12);
    std::copy(m_salt.cbegin(), m_salt.cend(), header.begin() + 16);
    const QByteArray nonce = randomBytes(kNonceSize);
    QByteArray mac(kMacSize, Qt::Uninitialized);
    QByteArray cipher(plain.size(), Qt::Uninitialized);
    crypto_aead_lock(reinterpret_cast<quint8 *>(cipher.data()), reinterpret_cast<quint8 *>(mac.data()),
                     reinterpret_cast<const quint8 *>(m_key.constData()), reinterpret_cast<const quint8 *>(nonce.constData()),
                     reinterpret_cast<const quint8 *>(header.constData()), size_t(header.size()),
                     reinterpret_cast<const quint8 *>(plain.constData()), size_t(plain.size()));
    wipe(plain);
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(header + nonce + mac + cipher) < 0 || !file.commit()) {
        m_error = SecretText::tr("The vault cannot be written: %1").arg(file.errorString());
        return false;
    }
    return true;
}

std::optional<QString> VaultSecretStore::read(const QString &key) const
{
    if (!m_open || !m_values.contains(key))
        return std::nullopt;
    return m_values.value(key);
}

bool VaultSecretStore::write(const QString &key, const QString &value)
{
    if (!m_open) {
        m_error = SecretText::tr("The vault is locked.");
        return false;
    }
    m_values.insert(key, value);
    return save();
}

bool VaultSecretStore::remove(const QString &key)
{
    if (!m_open) {
        m_error = SecretText::tr("The vault is locked.");
        return false;
    }
    if (m_values.remove(key) == 0)
        return true;
    return save();
}

QStringList VaultSecretStore::keys() const
{
    return m_open ? m_values.keys() : QStringList();
}

// ---------------------------------------------------------------- keychain

KeychainSecretStore::KeychainSecretStore(QString prefix)
    : m_prefix(std::move(prefix))
{
}

bool KeychainSecretStore::isAvailable()
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

std::optional<QString> KeychainSecretStore::read(const QString &key) const
{
#ifdef Q_OS_WIN
    const std::wstring target = (m_prefix + key).toStdWString();
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) {
        if (GetLastError() != ERROR_NOT_FOUND)
            m_error = SecretText::tr("The Windows Credential Manager cannot be read (error %1).").arg(GetLastError());
        return std::nullopt;
    }
    const QString value = QString::fromUtf8(reinterpret_cast<const char *>(credential->CredentialBlob),
                                            qsizetype(credential->CredentialBlobSize));
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    return value;
#else
    Q_UNUSED(key);
    m_error = SecretText::tr("The system keychain is not available here.");
    return std::nullopt;
#endif
}

bool KeychainSecretStore::write(const QString &key, const QString &value)
{
#ifdef Q_OS_WIN
    const std::wstring target = (m_prefix + key).toStdWString();
    const std::wstring user = QStringLiteral("w+").toStdWString();
    QByteArray blob = value.toUtf8();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.UserName = const_cast<LPWSTR>(user.c_str());
    credential.CredentialBlobSize = DWORD(blob.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(blob.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE; // this user on this computer
    const bool ok = CredWriteW(&credential, 0);
    wipe(blob);
    if (!ok)
        m_error = SecretText::tr("The Windows Credential Manager cannot be written (error %1).").arg(GetLastError());
    return ok;
#else
    Q_UNUSED(key);
    Q_UNUSED(value);
    m_error = SecretText::tr("The system keychain is not available here.");
    return false;
#endif
}

bool KeychainSecretStore::remove(const QString &key)
{
#ifdef Q_OS_WIN
    const std::wstring target = (m_prefix + key).toStdWString();
    if (!CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND) {
        m_error = SecretText::tr("The Windows Credential Manager cannot be written (error %1).").arg(GetLastError());
        return false;
    }
    return true;
#else
    Q_UNUSED(key);
    return false;
#endif
}

QStringList KeychainSecretStore::keys() const
{
    QStringList keys;
#ifdef Q_OS_WIN
    const std::wstring filter = (m_prefix + QStringLiteral("*")).toStdWString();
    DWORD count = 0;
    PCREDENTIALW *credentials = nullptr;
    if (CredEnumerateW(filter.c_str(), 0, &count, &credentials)) {
        for (DWORD i = 0; i < count; ++i)
            keys << QString::fromWCharArray(credentials[i]->TargetName).mid(m_prefix.size());
        CredFree(credentials);
    }
#endif
    return keys;
}

} // namespace wplus
