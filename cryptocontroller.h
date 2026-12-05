#pragma once

#include <QObject>
#include <QFutureWatcher>
#include <QStringList>
#include <QVariantList>

class CryptoController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString privateKeyPath READ privateKeyPath NOTIFY keysChanged)
    Q_PROPERTY(QString publicKeyPath READ publicKeyPath NOTIFY keysChanged)

public:
    explicit CryptoController(QObject *parent = nullptr);

    bool busy() const { return m_busy; }
    QString privateKeyPath() const { return m_privateKeyPath; }
    QString publicKeyPath() const { return m_publicKeyPath; }

    Q_INVOKABLE bool generateKeyPair(const QString &passphrase);
    Q_INVOKABLE bool restorePublicKey(const QString &privateKeyInput, const QString &passphrase);
    Q_INVOKABLE void rememberPrivateKey(const QString &privateKeyInput);
    Q_INVOKABLE bool encryptFiles(const QVariantList &files, const QString &outputFolder,
                                  const QString &publicKeyInput);
    Q_INVOKABLE bool decryptFiles(const QVariantList &files, const QString &outputFolder,
                                  const QString &privateKeyInput, const QString &passphrase);
    Q_INVOKABLE bool backupKeys(const QString &folder);
    Q_INVOKABLE void openFolder(const QString &folder);

signals:
    void busyChanged();
    void keysChanged();
    void operationFinished(bool success, const QString &message, const QString &outputFolder);
    void errorOccurred(const QString &message);
    void backupSuggested();

private:
    static QString encryptFilesImpl(const QStringList &files, const QString &outputFolder,
                                    const QString &publicKeyInput);
    static QString decryptFilesImpl(const QStringList &files, const QString &outputFolder,
                                    const QString &privateKeyInput, const QString &passphrase);
    QString m_privateKeyPath;
    QString m_publicKeyPath;
    QString m_keyDirectory;
    QFutureWatcher<QString> m_watcher;
    QString m_operationOutputFolder;
    bool m_busy = false;
};
