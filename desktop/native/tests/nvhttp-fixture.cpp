// Exercise the real patched native HTTP boundary without decoding video or
// contacting a production host. Python supplies a loopback TLS protocol fixture.
#include "backend/nvhttp.h"
#include "backend/identitymanager.h"
#include "backend/nvpairingmanager.h"
#include "cli/farloombridge.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTimer>
#include <atomic>

int main(int argc, char** argv)
{
    QCoreApplication::setOrganizationName("Moonlight Game Streaming Project");
    QCoreApplication::setOrganizationDomain("moonlight-stream.com");
    QCoreApplication::setApplicationName("Moonlight");
    QCoreApplication application(argc, argv);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::currentPath());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, QDir::currentPath());
    const auto args = application.arguments();
    const QString action = args.value(1);
    if(action=="client-only"){
        IdentityManager::get();QSettings settings;settings.remove("hosts");settings.remove("hostsbackup");
        settings.setValue("fixture-preserve","unchanged");settings.sync();
        QFile client("client.pem");if(!client.open(QIODevice::WriteOnly))return 2;client.write(settings.value("certificate").toByteArray());
        fputs("{\"client_identity_prepared\":true}\n",stdout);return 0;
    }
    if(action=="mismatch-client-key"){
        QSettings settings;QFile replacement(args.value(2));if(!replacement.open(QIODevice::ReadOnly))return 2;
        settings.setValue("key",replacement.readAll());settings.sync();return 0;
    }
    if (action == "error-text") {
        puts(QJsonDocument(QJsonObject{{"error", FarloomBridge::displayError(args.value(2))}})
                 .toJson(QJsonDocument::Compact).constData());
        return 0;
    }
    if (action == "pair-key-vectors") {
        const auto salt = QByteArray::fromHex("000102030405060708090a0b0c0d0e0f");
        QJsonArray values;
        for (const auto algorithm : {QCryptographicHash::Sha1, QCryptographicHash::Sha256}) {
            for (const auto pin : {"0214", "0335", "0605", "0098"}) {
                values.append(QString::fromLatin1(NvPairingManager::derivePairingKey(salt, pin, algorithm).toHex()));
            }
        }
        puts(QJsonDocument(values).toJson(QJsonDocument::Compact).constData());
        return 0;
    }
    QFile certFile(args.value(2));
    if (!certFile.open(QIODevice::ReadOnly)) return 2;
    const auto certData = certFile.readAll();
    const int httpsPort = args.value(3).toInt();
    const QString uuid = args.value(4);
    const int appId = args.value(5).toInt();
    const QString appName = args.value(6);
    try {
        IdentityManager::get();
        if (action == "seed") {
            QSettings settings;
            settings.beginWriteArray("hosts", 1);
            settings.setArrayIndex(0);
            settings.setValue("hostname", "Loopback fixture");
            settings.setValue("uuid", uuid);
            settings.setValue("srvcert", certData);
            settings.setValue("manualaddress", "127.0.0.1");
            settings.setValue("manualport", httpsPort + 5);
            settings.setValue("nvidiasw", false);
            settings.beginWriteArray("apps", 1);
            settings.setArrayIndex(0);
            settings.setValue("id", appId);
            settings.setValue("name", appName);
            settings.setValue("hidden", true);
            settings.setValue("directlaunch", true);
            settings.endArray();
            settings.endArray();
            settings.sync();
            QFile client("client.pem");
            if (!client.open(QIODevice::WriteOnly)) return 2;
            client.write(settings.value("certificate").toByteArray());
            fputs("{\"seeded\":true}\n", stdout);
            return 0;
        }
        std::atomic<bool> cancelled{false};
        if (action == "cancel") QTimer::singleShot(100, [&] { cancelled.store(true); });
        NvHTTP http(NvAddress("127.0.0.1", uint16_t(httpsPort + 5)), uint16_t(httpsPort),
                    QSslCertificate(certData), true);
        http.setAuthenticatedMode(uuid, &cancelled);
        if (action == "displays") {
            const auto data = QJsonDocument(http.getSessionDisplays(appId, 1200)).toJson(QJsonDocument::Compact);
            fwrite(data.constData(), 1, size_t(data.size()), stdout);
            fputc('\n', stdout);
        }
        else if (action == "inspect" || action == "cancel") {
            const auto info = http.getAuthenticatedServerInfo();
            QJsonArray ids;
            for (const auto& app : http.getAppList()) ids.append(app.id);
            const auto data = QJsonDocument(QJsonObject{{"current_app_id", NvHTTP::getCurrentGame(info)},
                                                       {"app_ids", ids}}).toJson(QJsonDocument::Compact);
            fwrite(data.constData(), 1, size_t(data.size()), stdout);
            fputc('\n', stdout);
        }
        else {
            NvApp app;
            app.id = appId;
            app.name = appName;
            http.setSessionGuard(app, action == "resume");
            STREAM_CONFIGURATION config;
            LiInitializeStreamConfiguration(&config);
            config.width = 1920;
            config.height = 1080;
            config.fps = 60;
            config.supportedVideoFormats = VIDEO_FORMAT_H264;
            config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
            QString sessionUrl;
            http.startApp(action == "resume" ? "resume" : "launch", false, appId,
                          &config, false, false, 0, false, sessionUrl);
            fputs("{\"native_request_completed\":true}\n", stdout);
        }
        return 0;
    }
    catch (const GfeHttpResponseException& error) {
        const auto data = QJsonDocument(QJsonObject{{"error_code", error.getStatusCode()},
                                                   {"error", error.toQString()}}).toJson(QJsonDocument::Compact);
        fwrite(data.constData(), 1, size_t(data.size()), stdout);
        fputc('\n', stdout);
        return 3;
    }
    catch (const QtNetworkReplyException& error) {
        const auto data = QJsonDocument(QJsonObject{{"error_code", int(error.getError())},
                                                   {"error", error.toQString()}}).toJson(QJsonDocument::Compact);
        fwrite(data.constData(), 1, size_t(data.size()), stdout);
        fputc('\n', stdout);
        return error.getError() == QNetworkReply::OperationCanceledError ? 4 : 3;
    }
}
