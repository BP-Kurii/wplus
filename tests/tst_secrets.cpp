// Secret storage: Monocypher against its own known-answer vectors
// (Argon2id, XChaCha20-Poly1305), the encrypted vault (wrong password, changed file,
// changing the password, locking) and the Windows Credential Manager (opt-in).

#include "app/SecretStore.h"
#include "monocypher_vectors.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <monocypher.h>

#include <vector>

using namespace wplus;

namespace {

QByteArray hex(const char *text)
{
    return QByteArray::fromHex(QByteArray(text));
}

quint32 le32(const char *text)
{
    const QByteArray bytes = hex(text);
    return quint32(quint8(bytes[0])) | quint32(quint8(bytes[1])) << 8 | quint32(quint8(bytes[2])) << 16
           | quint32(quint8(bytes[3])) << 24;
}

const quint8 *bytes(const QByteArray &data)
{
    return reinterpret_cast<const quint8 *>(data.constData());
}

// Small parameters: the tests run Argon2id many times.
VaultSecretStore::Parameters fast()
{
    VaultSecretStore::Parameters parameters;
    parameters.blocks = 64;
    parameters.passes = 1;
    return parameters;
}

} // namespace

class TestSecrets : public QObject
{
    Q_OBJECT

private slots:
    void argon2idVectors()
    {
        for (const auto &v : monocypher_vectors::argon2id) {
            crypto_argon2_config config{};
            config.algorithm = le32(v[0]);
            config.nb_blocks = le32(v[1]);
            config.nb_passes = le32(v[2]);
            config.nb_lanes = le32(v[3]);
            QCOMPARE(config.algorithm, quint32(CRYPTO_ARGON2_ID));
            const QByteArray pass = hex(v[4]), salt = hex(v[5]), key = hex(v[6]), ad = hex(v[7]), expected = hex(v[8]);
            crypto_argon2_inputs inputs{bytes(pass), bytes(salt), quint32(pass.size()), quint32(salt.size())};
            crypto_argon2_extras extras{bytes(key), bytes(ad), quint32(key.size()), quint32(ad.size())};
            std::vector<quint8> work(size_t(config.nb_blocks) * 1024);
            QByteArray out(expected.size(), '\0');
            crypto_argon2(reinterpret_cast<quint8 *>(out.data()), quint32(out.size()), work.data(), config, inputs, extras);
            QCOMPARE(out.toHex(), expected.toHex());
        }
    }

    void xchacha20Poly1305Vectors()
    {
        for (const auto &v : monocypher_vectors::aead) {
            const QByteArray key = hex(v[0]), nonce = hex(v[1]), ad = hex(v[2]), text = hex(v[3]), expected = hex(v[4]);
            QByteArray mac(16, '\0');
            QByteArray cipher(text.size(), '\0');
            crypto_aead_lock(reinterpret_cast<quint8 *>(cipher.data()), reinterpret_cast<quint8 *>(mac.data()), bytes(key),
                             bytes(nonce), bytes(ad), size_t(ad.size()), bytes(text), size_t(text.size()));
            QCOMPARE((mac + cipher).toHex(), expected.toHex());
            // And back.
            QByteArray plain(cipher.size(), '\0');
            QCOMPARE(crypto_aead_unlock(reinterpret_cast<quint8 *>(plain.data()), bytes(mac), bytes(key), bytes(nonce), bytes(ad),
                                        size_t(ad.size()), bytes(cipher), size_t(cipher.size())),
                     0);
            QCOMPARE(plain, text);
        }
    }

    void vault()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("api-secrets.vault");
        VaultSecretStore vault(path, fast());
        QVERIFY(!vault.exists());
        QVERIFY(!vault.isOpen());
        QVERIFY(!vault.write("x", "y")); // locked
        QVERIFY(!vault.create(QString()));
        QVERIFY(vault.create("correct horse"));
        QVERIFY(vault.exists() && vault.isOpen());
        QVERIFY(vault.write("env/dev/token", "s3cr3t-ä€"));
        QVERIFY(vault.write("global/key", "k"));
        QCOMPARE(vault.read("env/dev/token").value_or(QString()), QStringLiteral("s3cr3t-ä€"));
        // Nothing of it in clear text in the file.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray data = file.readAll();
        file.close();
        QVERIFY(data.startsWith("WPVAULT1"));
        QVERIFY(!data.contains("s3cr3t"));
        QVERIFY(!data.contains("env/dev"));

        vault.lock();
        QVERIFY(!vault.isOpen());
        QVERIFY(!vault.read("global/key"));
        QVERIFY(!vault.unlock("wrong"));
        QVERIFY(vault.lastError().contains("wrong"));
        QVERIFY(vault.unlock("correct horse"));
        QCOMPARE(vault.keys(), (QStringList{"env/dev/token", "global/key"}));
        QVERIFY(vault.remove("global/key"));

        // Another vault object (a new session) reads the same.
        VaultSecretStore other(path, fast());
        QVERIFY(other.unlock("correct horse"));
        QCOMPARE(other.keys(), QStringList{"env/dev/token"});

        // A new password: the old one no longer works.
        QVERIFY(vault.changePassword("battery staple"));
        VaultSecretStore third(path, fast());
        QVERIFY(!third.unlock("correct horse"));
        QVERIFY(third.unlock("battery staple"));
        QCOMPARE(third.read("env/dev/token").value_or(QString()), QStringLiteral("s3cr3t-ä€"));
    }

    void changedFilesAreDetected()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("v.vault");
        VaultSecretStore vault(path, fast());
        QVERIFY(vault.create("pw"));
        QVERIFY(vault.write("a", "b"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray original = file.readAll();
        file.close();
        // A changed byte anywhere (header with the parameters, nonce, mac, text) is noticed.
        for (const int at : {9, 20, 40, 70, int(original.size()) - 1}) {
            QByteArray changed = original;
            changed[at] = char(changed[at] ^ 0x01);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(changed);
            file.close();
            VaultSecretStore reader(path, fast());
            QVERIFY2(!reader.unlock("pw"), qPrintable(QString::number(at)));
        }
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("WPVAULT1 too short");
        file.close();
        QVERIFY(!VaultSecretStore(path, fast()).unlock("pw"));
    }

    void memory()
    {
        MemorySecretStore store;
        QVERIFY(store.isOpen());
        QVERIFY(store.write("a", "1"));
        QCOMPARE(store.read("a").value_or(QString()), QStringLiteral("1"));
        QVERIFY(store.remove("a"));
        QVERIFY(!store.read("a"));
    }

    // Writes to the real Windows Credential Manager (and removes it again): opt-in.
    void windowsCredentialManager()
    {
        if (!qEnvironmentVariableIsSet("WPLUS_TEST_KEYCHAIN"))
            QSKIP("set WPLUS_TEST_KEYCHAIN=1 to test the system keychain");
        if (!KeychainSecretStore::isAvailable())
            QSKIP("no system keychain on this platform yet");
        KeychainSecretStore store(QStringLiteral("wplus-test:"));
        QVERIFY2(store.write("probe", "värde"), qPrintable(store.lastError()));
        QCOMPARE(store.read("probe").value_or(QString()), QStringLiteral("värde"));
        QVERIFY(store.keys().contains("probe"));
        QVERIFY(store.remove("probe"));
        QVERIFY(!store.read("probe"));
        QVERIFY(store.remove("probe")); // removing what is gone is fine
    }
};

QTEST_GUILESS_MAIN(TestSecrets)
#include "tst_secrets.moc"
