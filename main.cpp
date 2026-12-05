#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlApplicationEngine>
#include "cryptocontroller.h"

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName("GPFileCryptor");
    QCoreApplication::setApplicationName("GPFileCryptor");

    CryptoController crypto;

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("crypto", &crypto);
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
    engine.loadFromModule("GPFileCryptor", "Main");

    return QGuiApplication::exec();
}
