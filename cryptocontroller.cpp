#include "cryptocontroller.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>
#include <QUuid>
#include <QDesktopServices>
#include <QtConcurrent/QtConcurrentRun>

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include <algorithm>
#include <array>
#include <memory>

namespace {
constexpr int AesKeySize = 32;
constexpr int GcmNonceSize = 12;
constexpr int GcmTagSize = 16;
constexpr quint32 ChunkSize = 1024 * 1024;
constexpr quint32 MaxNameSize = 4096;
const QByteArray FileMagic("GPFC", 4);

using PkeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using PkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;
using CipherCtxPtr = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using P8InfoPtr = std::unique_ptr<PKCS8_PRIV_KEY_INFO, decltype(&PKCS8_PRIV_KEY_INFO_free)>;
using X509SigPtr = std::unique_ptr<X509_SIG, decltype(&X509_SIG_free)>;

struct WipeBytes {
    QByteArray *bytes;
    ~WipeBytes() {
        if (bytes && !bytes->isEmpty())
            OPENSSL_cleanse(bytes->data(), static_cast<size_t>(bytes->size()));
    }
};

QString opensslError(const QString &prefix)
{
    const unsigned long code = ERR_get_error();
    if (!code)
        return prefix;
    std::array<char, 256> text{};
    ERR_error_string_n(code, text.data(), text.size());
    return prefix + QStringLiteral(": ") + QString::fromLatin1(text.data());
}

QString localPath(const QString &input)
{
    const QUrl url(input);
    return url.isLocalFile() ? url.toLocalFile() : input;
}

QByteArray readKeyBytes(const QString &input, QString *error)
{
    const QString value = input.trimmed();
    if (value.startsWith(QStringLiteral("-----BEGIN ")))
        return value.toUtf8();
    QFile file(localPath(value));
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Cannot open key file: %1").arg(file.errorString());
        return {};
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *error = QStringLiteral("Cannot read key file: %1").arg(file.errorString());
        return {};
    }
    return bytes;
}

PkeyPtr readPublicKey(const QString &input, QString *error)
{
    const QByteArray bytes = readKeyBytes(input, error);
    if (bytes.isEmpty())
        return PkeyPtr(nullptr, EVP_PKEY_free);
    BioPtr bio(BIO_new_mem_buf(bytes.constData(), bytes.size()), BIO_free);
    EVP_PKEY *key = bio ? PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr) : nullptr;
    if (!key) {
        *error = opensslError(QStringLiteral("The public key is not a valid PEM key"));
        return PkeyPtr(nullptr, EVP_PKEY_free);
    }
    PkeyPtr result(key, EVP_PKEY_free);
    if (EVP_PKEY_is_a(result.get(), "RSA") != 1 || EVP_PKEY_get_bits(result.get()) < 3072) {
        *error = QStringLiteral("Use an RSA public key of at least 3072 bits.");
        return PkeyPtr(nullptr, EVP_PKEY_free);
    }
    return result;
}

PkeyPtr readPrivateKey(const QString &input, const QString &passphrase, QString *error)
{
    const QByteArray bytes = readKeyBytes(input, error);
    if (bytes.isEmpty())
        return PkeyPtr(nullptr, EVP_PKEY_free);
    QByteArray password = passphrase.toUtf8();
    const WipeBytes wipePassword{&password};
    BioPtr bio(BIO_new_mem_buf(bytes.constData(), bytes.size()), BIO_free);
    EVP_PKEY *key = bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr,
                                                  const_cast<char *>(password.constData())) : nullptr;
    if (!key) {
        *error = opensslError(QStringLiteral("Could not read the private key. Check the file and passphrase."));
        return PkeyPtr(nullptr, EVP_PKEY_free);
    }
    PkeyPtr result(key, EVP_PKEY_free);
    if (EVP_PKEY_is_a(result.get(), "RSA") != 1 || EVP_PKEY_get_bits(result.get()) < 3072) {
        *error = QStringLiteral("Use an RSA private key of at least 3072 bits.");
        return PkeyPtr(nullptr, EVP_PKEY_free);
    }
    return result;
}

bool rsaOaep(bool encrypt, EVP_PKEY *key, const QByteArray &input, QByteArray *output, QString *error)
{
    PkeyCtxPtr ctx(EVP_PKEY_CTX_new(key, nullptr), EVP_PKEY_CTX_free);
    if (!ctx || (encrypt ? EVP_PKEY_encrypt_init(ctx.get()) : EVP_PKEY_decrypt_init(ctx.get())) <= 0
        || EVP_PKEY_CTX_set_rsa_padding(ctx.get(), RSA_PKCS1_OAEP_PADDING) <= 0
        || EVP_PKEY_CTX_set_rsa_oaep_md(ctx.get(), EVP_sha256()) <= 0
        || EVP_PKEY_CTX_set_rsa_mgf1_md(ctx.get(), EVP_sha256()) <= 0) {
        *error = opensslError(QStringLiteral("Cannot initialise RSA-OAEP"));
        return false;
    }
    size_t outputSize = 0;
    int rc = encrypt ? EVP_PKEY_encrypt(ctx.get(), nullptr, &outputSize,
                                         reinterpret_cast<const unsigned char *>(input.constData()), input.size())
                     : EVP_PKEY_decrypt(ctx.get(), nullptr, &outputSize,
                                         reinterpret_cast<const unsigned char *>(input.constData()), input.size());
    if (rc <= 0 || outputSize > 16384) {
        *error = opensslError(QStringLiteral("RSA key processing failed"));
        return false;
    }
    output->resize(static_cast<qsizetype>(outputSize));
    rc = encrypt ? EVP_PKEY_encrypt(ctx.get(), reinterpret_cast<unsigned char *>(output->data()), &outputSize,
                                     reinterpret_cast<const unsigned char *>(input.constData()), input.size())
                 : EVP_PKEY_decrypt(ctx.get(), reinterpret_cast<unsigned char *>(output->data()), &outputSize,
                                     reinterpret_cast<const unsigned char *>(input.constData()), input.size());
    if (rc <= 0) {
        *error = opensslError(QStringLiteral("RSA-OAEP operation failed"));
        return false;
    }
    output->resize(static_cast<qsizetype>(outputSize));
    return true;
}

QByteArray makeNonce(const QByteArray &prefix, quint64 counter)
{
    QByteArray nonce = prefix;
    for (int i = 7; i >= 0; --i)
        nonce.append(static_cast<char>((counter >> (i * 8)) & 0xff));
    return nonce;
}

QByteArray recordAad(const QByteArray &header, quint64 counter, quint32 length)
{
    QByteArray aad = header;
    for (int i = 7; i >= 0; --i)
        aad.append(static_cast<char>((counter >> (i * 8)) & 0xff));
    aad.append(static_cast<char>((length >> 24) & 0xff));
    aad.append(static_cast<char>((length >> 16) & 0xff));
    aad.append(static_cast<char>((length >> 8) & 0xff));
    aad.append(static_cast<char>(length & 0xff));
    return aad;
}

bool encryptRecord(QFile &out, const QByteArray &key, const QByteArray &prefix,
                   const QByteArray &header, quint64 counter, const QByteArray &plain,
                   QString *error)
{
    if (plain.size() < 0 || plain.size() > static_cast<qsizetype>(ChunkSize)) {
        *error = QStringLiteral("An internal data chunk is outside the permitted size.");
        return false;
    }
    const quint32 length = static_cast<quint32>(plain.size());
    const QByteArray aad = recordAad(header, counter, length);
    const QByteArray nonce = makeNonce(prefix, counter);
    CipherCtxPtr ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    int n = 0;
    QByteArray cipher(plain.size() + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    std::array<unsigned char, GcmTagSize> tag{};
    if (!ctx || EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, nonce.size(), nullptr) != 1
        || EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()),
                             reinterpret_cast<const unsigned char *>(nonce.constData())) != 1
        || EVP_EncryptUpdate(ctx.get(), nullptr, &n,
                             reinterpret_cast<const unsigned char *>(aad.constData()), aad.size()) != 1
        || (!plain.isEmpty() && EVP_EncryptUpdate(ctx.get(),
                             reinterpret_cast<unsigned char *>(cipher.data()), &n,
                             reinterpret_cast<const unsigned char *>(plain.constData()), plain.size()) != 1)) {
        *error = opensslError(QStringLiteral("AES-256-GCM encryption failed"));
        return false;
    }
    int total = plain.isEmpty() ? 0 : n;
    if (EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char *>(cipher.data()) + total, &n) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, tag.size(), tag.data()) != 1) {
        *error = opensslError(QStringLiteral("AES-256-GCM finalisation failed"));
        return false;
    }
    total += n;
    cipher.resize(total);
    QByteArray record;
    record.append(static_cast<char>((length >> 24) & 0xff));
    record.append(static_cast<char>((length >> 16) & 0xff));
    record.append(static_cast<char>((length >> 8) & 0xff));
    record.append(static_cast<char>(length & 0xff));
    record += cipher;
    record.append(reinterpret_cast<const char *>(tag.data()), tag.size());
    if (out.write(record) != record.size()) {
        *error = QStringLiteral("Cannot write encrypted output: %1").arg(out.errorString());
        return false;
    }
    return true;
}

bool decryptRecord(QFile &in, const QByteArray &key, const QByteArray &prefix,
                   const QByteArray &header, quint64 counter, quint32 length,
                   QByteArray *plain, QString *error)
{
    QByteArray cipher(static_cast<qsizetype>(length), Qt::Uninitialized);
    std::array<unsigned char, GcmTagSize> tag{};
    if (in.read(cipher.data(), cipher.size()) != cipher.size()
        || in.read(reinterpret_cast<char *>(tag.data()), tag.size()) != tag.size()) {
        *error = QStringLiteral("Encrypted file is truncated or damaged.");
        return false;
    }
    const QByteArray aad = recordAad(header, counter, length);
    const QByteArray nonce = makeNonce(prefix, counter);
    CipherCtxPtr ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    plain->resize(length + EVP_MAX_BLOCK_LENGTH);
    int n = 0;
    if (!ctx || EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, nonce.size(), nullptr) != 1
        || EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr,
                             reinterpret_cast<const unsigned char *>(key.constData()),
                             reinterpret_cast<const unsigned char *>(nonce.constData())) != 1
        || EVP_DecryptUpdate(ctx.get(), nullptr, &n,
                             reinterpret_cast<const unsigned char *>(aad.constData()), aad.size()) != 1
        || (!cipher.isEmpty() && EVP_DecryptUpdate(ctx.get(),
                             reinterpret_cast<unsigned char *>(plain->data()), &n,
                             reinterpret_cast<const unsigned char *>(cipher.constData()), cipher.size()) != 1)
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, tag.size(), tag.data()) != 1) {
        *error = opensslError(QStringLiteral("AES-256-GCM decryption failed"));
        return false;
    }
    int total = cipher.isEmpty() ? 0 : n;
    if (EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char *>(plain->data()) + total, &n) != 1) {
        *error = QStringLiteral("Authentication failed. The file, key, or passphrase is wrong.");
        return false;
    }
    plain->resize(total + n);
    return true;
}

bool readU32(QFile &file, quint32 *value)
{
    char bytes[4];
    if (file.read(bytes, 4) != 4)
        return false;
    *value = (quint32(static_cast<unsigned char>(bytes[0])) << 24)
           | (quint32(static_cast<unsigned char>(bytes[1])) << 16)
           | (quint32(static_cast<unsigned char>(bytes[2])) << 8)
           | quint32(static_cast<unsigned char>(bytes[3]));
    return true;
}

QString encryptOne(const QString &sourcePath, const QString &outputFolder,
                   EVP_PKEY *publicKey, QString *error)
{
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Cannot open %1: %2").arg(QFileInfo(sourcePath).fileName(), source.errorString());
        return {};
    }
    // Do not leak the original filename in the visible encrypted-file name.
    const QString outputPath = QDir(outputFolder).filePath(
        QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".enc"));
    if (QFileInfo::exists(outputPath)) {
        *error = QStringLiteral("Output already exists: %1").arg(QFileInfo(outputPath).fileName());
        return {};
    }
    QTemporaryFile output(QDir(outputFolder).filePath(QStringLiteral(".gpfc-XXXXXX.tmp")));
    if (!output.open()) {
        *error = QStringLiteral("Cannot create output in %1: %2").arg(outputFolder, output.errorString());
        return {};
    }

    QByteArray key(AesKeySize, Qt::Uninitialized);
    const WipeBytes wipeKey{&key};
    QByteArray prefix(4, Qt::Uninitialized);
    if (RAND_bytes(reinterpret_cast<unsigned char *>(key.data()), key.size()) != 1
        || RAND_bytes(reinterpret_cast<unsigned char *>(prefix.data()), prefix.size()) != 1) {
        *error = opensslError(QStringLiteral("Secure random generation failed"));
        return {};
    }
    QByteArray wrappedKey;
    if (!rsaOaep(true, publicKey, key, &wrappedKey, error))
        return {};
    QByteArray header = FileMagic;
    header.append(char(1));
    header.append(static_cast<char>((wrappedKey.size() >> 8) & 0xff));
    header.append(static_cast<char>(wrappedKey.size() & 0xff));
    header += wrappedKey;
    header += prefix;
    if (output.write(header) != header.size()) {
        *error = QStringLiteral("Cannot write encrypted file header: %1").arg(output.errorString());
        return {};
    }

    const QByteArray name = QFileInfo(sourcePath).fileName().toUtf8();
    if (name.isEmpty() || name.size() > MaxNameSize
        || !encryptRecord(output, key, prefix, header, 0, name, error))
        return {};

    quint64 counter = 1;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(ChunkSize);
        if (chunk.isEmpty() && source.error() != QFileDevice::NoError) {
            *error = QStringLiteral("Cannot read %1: %2").arg(QFileInfo(sourcePath).fileName(), source.errorString());
            return {};
        }
        if (chunk.isEmpty())
            break;
        if (!encryptRecord(output, key, prefix, header, counter++, chunk, error))
            return {};
    }
    if (!encryptRecord(output, key, prefix, header, counter, {}, error)
        || !output.flush()) {
        if (error->isEmpty())
            *error = QStringLiteral("Cannot finish encrypted file: %1").arg(output.errorString());
        return {};
    }
    output.close();
    if (QFileInfo::exists(outputPath) || !output.rename(outputPath)) {
        QFile::remove(output.fileName());
        *error = QStringLiteral("Cannot safely create output file %1.").arg(QFileInfo(outputPath).fileName());
        return {};
    }
    output.setAutoRemove(false);
    return outputPath;
}

QString decryptOne(const QString &sourcePath, const QString &outputFolder,
                   EVP_PKEY *privateKey, const QString &passphrase, QString *error)
{
    Q_UNUSED(passphrase);
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Cannot open encrypted file: %1").arg(source.errorString());
        return {};
    }
    QByteArray start = source.read(7);
    if (start.size() != 7 || start.left(4) != FileMagic || static_cast<unsigned char>(start[4]) != 1) {
        *error = QStringLiteral("This is not a supported GP File Cryptor .enc file.");
        return {};
    }
    const quint32 wrappedSize = (quint32(static_cast<unsigned char>(start[5])) << 8)
                              | quint32(static_cast<unsigned char>(start[6]));
    const int expectedWrappedSize = EVP_PKEY_get_size(privateKey);
    if (wrappedSize != static_cast<quint32>(expectedWrappedSize)) {
        *error = QStringLiteral("This encrypted file was not made for the selected key.");
        return {};
    }
    const QByteArray wrappedKey = source.read(wrappedSize);
    const QByteArray prefix = source.read(4);
    if (wrappedKey.size() != wrappedSize || prefix.size() != 4) {
        *error = QStringLiteral("Encrypted file header is truncated.");
        return {};
    }
    const QByteArray header = start + wrappedKey + prefix;
    QByteArray key;
    const WipeBytes wipeKey{&key};
    if (!rsaOaep(false, privateKey, wrappedKey, &key, error) || key.size() != AesKeySize)
        return {};

    quint32 length = 0;
    if (!readU32(source, &length) || length == 0 || length > MaxNameSize) {
        *error = QStringLiteral("Encrypted file has an invalid filename record.");
        return {};
    }
    QByteArray metadata;
    if (!decryptRecord(source, key, prefix, header, 0, length, &metadata, error))
        return {};
    const QString name = QString::fromUtf8(metadata.constData(), metadata.size());
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QChar::Null) || name.contains(QLatin1Char(':'))
        || name.toUtf8() != metadata) {
        *error = QStringLiteral("The decrypted filename is invalid.");
        return {};
    }
    const QString outputPath = QDir(outputFolder).filePath(name);
    if (QFileInfo::exists(outputPath)) {
        *error = QStringLiteral("Output already exists: %1").arg(name);
        return {};
    }
    QTemporaryFile output(QDir(outputFolder).filePath(QStringLiteral(".gpfc-XXXXXX.tmp")));
    if (!output.open()) {
        *error = QStringLiteral("Cannot create output in %1: %2").arg(outputFolder, output.errorString());
        return {};
    }

    quint64 counter = 1;
    for (;;) {
        if (!readU32(source, &length)) {
            *error = QStringLiteral("Encrypted file is truncated (missing authenticated end marker).");
            return {};
        }
        if (length > ChunkSize) {
            *error = QStringLiteral("Encrypted file contains an oversized record.");
            return {};
        }
        QByteArray plain;
        if (!decryptRecord(source, key, prefix, header, counter++, length, &plain, error)) {
            return {};
        }
        if (length == 0) {
            if (!source.atEnd()) {
                *error = QStringLiteral("Encrypted file contains unexpected data after its end marker.");
                QFile::remove(output.fileName());
                return {};
            }
            break;
        }
        if (output.write(plain) != plain.size()) {
            *error = QStringLiteral("Cannot write decrypted output: %1").arg(output.errorString());
            return {};
        }
    }
    if (!output.flush()) {
        *error = QStringLiteral("Cannot finish decrypted file: %1").arg(output.errorString());
        return {};
    }
    output.close();
    if (QFileInfo::exists(outputPath) || !output.rename(outputPath)) {
        QFile::remove(output.fileName());
        *error = QStringLiteral("Cannot safely create output file %1.").arg(name);
        return {};
    }
    output.setAutoRemove(false);
    return outputPath;
}

bool saveBytes(const QString &path, const QByteArray &bytes, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        *error = QStringLiteral("Cannot save key file %1: %2").arg(path, file.errorString());
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}
} // namespace

CryptoController::CryptoController(QObject *parent) : QObject(parent)
{
    QDir appData(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    appData.mkpath(QStringLiteral("keys"));
    m_keyDirectory = appData.filePath(QStringLiteral("keys"));
    m_privateKeyPath = QDir(m_keyDirectory).filePath(QStringLiteral("aes256.did"));
    m_publicKeyPath = QDir(m_keyDirectory).filePath(QStringLiteral("aes256.eid"));
    if (!QFileInfo::exists(m_privateKeyPath) || !QFileInfo::exists(m_publicKeyPath)) {
        m_privateKeyPath.clear();
        m_publicKeyPath.clear();
    }
    const QString rememberedPrivateKey = QSettings().value(QStringLiteral("keys/privateKeyPath")).toString();
    if (!rememberedPrivateKey.isEmpty() && QFileInfo::exists(rememberedPrivateKey)) {
        m_privateKeyPath = rememberedPrivateKey;
        const QString rememberedPublicKey = QSettings().value(QStringLiteral("keys/publicKeyPath")).toString();
        m_publicKeyPath = QFileInfo::exists(rememberedPublicKey) ? rememberedPublicKey : QString();
    }

    connect(&m_watcher, &QFutureWatcher<QString>::finished, this, [this] {
        const QString error = m_watcher.result();
        m_busy = false;
        emit busyChanged();
        emit operationFinished(error.isEmpty(), error.isEmpty()
                                   ? QStringLiteral("Operation completed successfully.") : error,
                               m_operationOutputFolder);
    });
}

bool CryptoController::generateKeyPair(const QString &passphrase)
{
    if (m_busy) {
        emit errorOccurred(QStringLiteral("Wait for the current operation to finish."));
        return false;
    }
    if (passphrase.size() < 12) {
        emit errorOccurred(QStringLiteral("Choose a private-key passphrase with at least 12 characters."));
        return false;
    }
    if (QFileInfo::exists(m_privateKeyPath) || QFileInfo::exists(m_publicKeyPath)) {
        emit errorOccurred(QStringLiteral("A key pair already exists in this user account. Back it up before replacing it."));
        return false;
    }

    PkeyCtxPtr ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY *rawKey = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) <= 0
        || EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), 3072) <= 0
        || EVP_PKEY_keygen(ctx.get(), &rawKey) <= 0) {
        emit errorOccurred(opensslError(QStringLiteral("RSA key generation failed")));
        return false;
    }
    PkeyPtr key(rawKey, EVP_PKEY_free);

    BioPtr privateBio(BIO_new(BIO_s_mem()), BIO_free);
    BioPtr publicBio(BIO_new(BIO_s_mem()), BIO_free);
    QByteArray password = passphrase.toUtf8();
    const WipeBytes wipePassword{&password};
    std::array<unsigned char, 16> salt{};
    P8InfoPtr privateInfo(EVP_PKEY2PKCS8(key.get()), PKCS8_PRIV_KEY_INFO_free);
    X509SigPtr encryptedPrivateKey(nullptr, X509_SIG_free);
    if (privateInfo && RAND_bytes(salt.data(), salt.size()) == 1) {
        encryptedPrivateKey.reset(PKCS8_encrypt(-1, EVP_aes_256_cbc(), password.constData(),
                                                password.size(), salt.data(), salt.size(),
                                                600000, privateInfo.get()));
    }
    if (!privateBio || !publicBio
        || !encryptedPrivateKey
        || PEM_write_bio_PKCS8(privateBio.get(), encryptedPrivateKey.get()) != 1
        || PEM_write_bio_PUBKEY(publicBio.get(), key.get()) != 1) {
        emit errorOccurred(opensslError(QStringLiteral("Could not encode the generated key pair")));
        return false;
    }
    char *privateData = nullptr;
    char *publicData = nullptr;
    const long privateLength = BIO_get_mem_data(privateBio.get(), &privateData);
    const long publicLength = BIO_get_mem_data(publicBio.get(), &publicData);
    const QString privPath = QDir(m_keyDirectory).filePath(QStringLiteral("aes256.did"));
    const QString pubPath = QDir(m_keyDirectory).filePath(QStringLiteral("aes256.eid"));
    QString error;
    if (privateLength <= 0 || publicLength <= 0
        || !saveBytes(privPath, QByteArray(privateData, privateLength), &error)
        || !saveBytes(pubPath, QByteArray(publicData, publicLength), &error)) {
        QFile::remove(privPath);
        QFile::remove(pubPath);
        emit errorOccurred(error.isEmpty() ? QStringLiteral("Key generation produced empty output.") : error);
        return false;
    }
    m_privateKeyPath = privPath;
    m_publicKeyPath = pubPath;
    emit keysChanged();
    emit backupSuggested();
    return true;
}

bool CryptoController::restorePublicKey(const QString &privateKeyInput, const QString &passphrase)
{
    const QString input = privateKeyInput.trimmed().isEmpty() ? m_privateKeyPath : privateKeyInput;
    if (input.isEmpty()) {
        emit errorOccurred(QStringLiteral("Choose a private key first."));
        return false;
    }
    QString error;
    PkeyPtr key = readPrivateKey(input, passphrase, &error);
    if (!key) {
        emit errorOccurred(error);
        return false;
    }
    BioPtr bio(BIO_new(BIO_s_mem()), BIO_free);
    if (!bio || PEM_write_bio_PUBKEY(bio.get(), key.get()) != 1) {
        emit errorOccurred(opensslError(QStringLiteral("Could not derive the public key")));
        return false;
    }
    char *data = nullptr;
    const long size = BIO_get_mem_data(bio.get(), &data);
    QString destination;
    if (input.startsWith(QStringLiteral("-----BEGIN "))) {
        destination = QDir(m_keyDirectory).filePath(QStringLiteral("aes256.eid"));
    } else {
        const QFileInfo privateFile(localPath(input));
        destination = privateFile.dir().filePath(privateFile.completeBaseName() + QStringLiteral(".eid"));
    }
    if (size <= 0 || !saveBytes(destination, QByteArray(data, size), &error)) {
        emit errorOccurred(error.isEmpty() ? QStringLiteral("Could not save the derived public key.") : error);
        return false;
    }
    m_publicKeyPath = destination;
    if (!input.startsWith(QStringLiteral("-----BEGIN ")))
        m_privateKeyPath = localPath(input);
    QSettings settings;
    if (!m_privateKeyPath.isEmpty())
        settings.setValue(QStringLiteral("keys/privateKeyPath"), m_privateKeyPath);
    settings.setValue(QStringLiteral("keys/publicKeyPath"), destination);
    emit keysChanged();
    emit operationFinished(true, QStringLiteral("Public key restored to %1").arg(destination),
                           QFileInfo(destination).absolutePath());
    return true;
}

void CryptoController::rememberPrivateKey(const QString &privateKeyInput)
{
    const QString input = privateKeyInput.trimmed();
    if (input.isEmpty() || input.startsWith(QStringLiteral("-----BEGIN ")))
        return;
    const QString path = localPath(input);
    if (!QFileInfo(path).isFile())
        return;
    m_privateKeyPath = path;
    const QFileInfo privateFile(path);
    const QString sidecarPublic = privateFile.dir().filePath(privateFile.completeBaseName()
                                                              + QStringLiteral(".eid"));
    QSettings settings;
    settings.setValue(QStringLiteral("keys/privateKeyPath"), path);
    if (QFileInfo::exists(sidecarPublic)) {
        m_publicKeyPath = sidecarPublic;
        settings.setValue(QStringLiteral("keys/publicKeyPath"), sidecarPublic);
    } else {
        m_publicKeyPath.clear();
        settings.remove(QStringLiteral("keys/publicKeyPath"));
    }
    emit keysChanged();
}

bool CryptoController::encryptFiles(const QVariantList &files, const QString &outputFolder,
                                    const QString &publicKeyInput)
{
    if (m_busy) {
        emit errorOccurred(QStringLiteral("Wait for the current operation to finish."));
        return false;
    }
    QStringList paths;
    for (const QVariant &file : files)
        paths.append(localPath(file.toString()));
    const QString localOutputFolder = localPath(outputFolder);
    if (paths.isEmpty() || !QDir(localOutputFolder).exists()) {
        emit errorOccurred(QStringLiteral("Choose at least one input file and a valid output folder."));
        return false;
    }
    QString error;
    PkeyPtr key = readPublicKey(publicKeyInput, &error);
    if (!key) {
        emit errorOccurred(error);
        return false;
    }
    m_busy = true;
    m_operationOutputFolder = localOutputFolder;
    emit busyChanged();
    m_watcher.setFuture(QtConcurrent::run([paths, localOutputFolder, publicKeyInput] {
        return encryptFilesImpl(paths, localOutputFolder, publicKeyInput);
    }));
    return true;
}

bool CryptoController::decryptFiles(const QVariantList &files, const QString &outputFolder,
                                    const QString &privateKeyInput, const QString &passphrase)
{
    if (m_busy) {
        emit errorOccurred(QStringLiteral("Wait for the current operation to finish."));
        return false;
    }
    QStringList paths;
    for (const QVariant &file : files)
        paths.append(localPath(file.toString()));
    const QString keyInput = privateKeyInput.trimmed().isEmpty() ? m_privateKeyPath : privateKeyInput;
    const QString localOutputFolder = localPath(outputFolder);
    if (paths.isEmpty() || !QDir(localOutputFolder).exists() || keyInput.isEmpty()) {
        emit errorOccurred(QStringLiteral("Choose .enc files, a private key, and a valid output folder."));
        return false;
    }
    QString error;
    PkeyPtr key = readPrivateKey(keyInput, passphrase, &error);
    if (!key) {
        emit errorOccurred(error);
        return false;
    }
    if (!keyInput.startsWith(QStringLiteral("-----BEGIN "))) {
        m_privateKeyPath = localPath(keyInput);
        QSettings settings;
        settings.setValue(QStringLiteral("keys/privateKeyPath"), m_privateKeyPath);
        const QFileInfo privateFile(m_privateKeyPath);
        const QString sidecarPublic = privateFile.dir().filePath(privateFile.completeBaseName()
                                                                  + QStringLiteral(".eid"));
        if (QFileInfo::exists(sidecarPublic)) {
            m_publicKeyPath = sidecarPublic;
            settings.setValue(QStringLiteral("keys/publicKeyPath"), m_publicKeyPath);
        } else {
            m_publicKeyPath.clear();
            settings.remove(QStringLiteral("keys/publicKeyPath"));
        }
        emit keysChanged();
    }
    m_busy = true;
    m_operationOutputFolder = localOutputFolder;
    emit busyChanged();
    m_watcher.setFuture(QtConcurrent::run([paths, localOutputFolder, keyInput, passphrase] {
        return decryptFilesImpl(paths, localOutputFolder, keyInput, passphrase);
    }));
    return true;
}

QString CryptoController::encryptFilesImpl(const QStringList &files, const QString &outputFolder,
                                            const QString &publicKeyInput)
{
    QString error;
    PkeyPtr key = readPublicKey(publicKeyInput, &error);
    if (!key)
        return error;
    for (const QString &path : files) {
        if (encryptOne(path, outputFolder, key.get(), &error).isEmpty())
            return QStringLiteral("%1\nNo further files were processed.").arg(error);
    }
    return {};
}

QString CryptoController::decryptFilesImpl(const QStringList &files, const QString &outputFolder,
                                            const QString &privateKeyInput, const QString &passphrase)
{
    QString error;
    PkeyPtr key = readPrivateKey(privateKeyInput, passphrase, &error);
    if (!key)
        return error;
    for (const QString &path : files) {
        if (!QFileInfo(path).fileName().endsWith(QStringLiteral(".enc"), Qt::CaseInsensitive))
            return QStringLiteral("Only .enc files can be decrypted: %1").arg(QFileInfo(path).fileName());
        if (decryptOne(path, outputFolder, key.get(), passphrase, &error).isEmpty())
            return QStringLiteral("%1\nNo further files were processed.").arg(error);
    }
    return {};
}

bool CryptoController::backupKeys(const QString &folder)
{
    const QString localFolder = localPath(folder);
    if (m_privateKeyPath.isEmpty() || m_publicKeyPath.isEmpty() || !QDir(localFolder).exists()) {
        emit errorOccurred(QStringLiteral("Key pair or backup folder is unavailable."));
        return false;
    }
    for (const QString &source : {m_privateKeyPath, m_publicKeyPath}) {
        const QString destination = QDir(localFolder).filePath(QFileInfo(source).fileName());
        if (QFileInfo::exists(destination)) {
            emit errorOccurred(QStringLiteral("Backup file already exists: %1").arg(destination));
            return false;
        }
        if (!QFile::copy(source, destination)) {
            emit errorOccurred(QStringLiteral("Could not copy key file to %1.").arg(destination));
            return false;
        }
        if (source == m_privateKeyPath)
            QFile::setPermissions(destination, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    return true;
}

void CryptoController::openFolder(const QString &folder)
{
    QString path = localPath(folder);
    const QFileInfo info(path);
    if (info.exists() && info.isFile())
        path = info.absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
