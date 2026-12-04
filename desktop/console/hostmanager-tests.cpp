#include "hostmanager.h"
#include "model.h"
#include "process.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

using namespace FarLoom;
namespace {
void write(const QString &path, const QByteArray &value) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("fixture write");
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(value);
}
} // namespace
class HostManagerTests : public QObject {
    Q_OBJECT
  private slots:
    void identityPersistsAndRefusesReplacement() {
        QTemporaryDir directory;
        const auto first = HostManager::identity(directory.path());
        QCOMPARE(HostManager::identity(directory.path()), first);
        QVERIFY(first["password"].toString().size() >= 48);
        const auto file = directory.filePath("local-identity.json");
        QVERIFY(QFile::setPermissions(file, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadOther));
        QVERIFY_EXCEPTION_THROWN(HostManager::identity(directory.path()), Error);
        QFile::remove(file);
        QDir().mkdir(directory.filePath("sunshine"));
        write(directory.filePath("sunshine/sunshine_state.json"),
              "{\"username\":\"old-user\",\"password\":\"old\"}");
        QVERIFY_EXCEPTION_THROWN(HostManager::identity(directory.path()), Error);
        QVERIFY(!QFileInfo::exists(file));
    }
    void identityDoesNotFollowSymlink() {
        QTemporaryDir directory;
        const auto outside = directory.filePath("existing.json");
        write(outside, "unchanged");
        QVERIFY(QFile::link(outside, directory.filePath("local-identity.json")));
        QVERIFY_EXCEPTION_THROWN(HostManager::identity(directory.path()), Error);
        QFile file(outside);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("unchanged"));
    }
    void actualOutputAndNetworkRemainSelected() {
        const auto outputs =
            HostManager::parseOutputs("DP-4 connected primary 3840x2160+0+0 (normal)\nHDMI-0 "
                                      "disconnected\nDP-0 connected 1920x1080-1920+0 (normal)\n");
        QCOMPARE(outputs.size(), 2);
        QCOMPARE(outputs[0].name, QString("DP-4"));
        QVERIFY(outputs[0].primary);
        QCOMPARE(HostManager::configuredOutput("output_name = DP-4\n"), QString("DP-4"));
        QVERIFY_EXCEPTION_THROWN(HostManager::configuredOutput("output_name=0\n"), Error);
        QVERIFY_EXCEPTION_THROWN(HostManager::configuredOutput("output_name=DP-4\noutput_name=DP-0"), Error);
        const auto network = HostManager::selectInterface(
            {{1, "eth0", "10.0.0.4"}, {2, "wlan0", "192.168.1.2"}, {3, "docker0", "172.17.0.1"}},
            "[{\"dev\":\"wlan0\"}]");
        QCOMPARE(network.address, QString("192.168.1.2"));
        QVERIFY_EXCEPTION_THROWN(HostManager::selectInterface({{1, "eth0", "8.8.8.8"}}, "[]"), Error);
    }
    void pendingAndRevokeIdentityMustBeUnambiguous() {
        const QJsonObject row{{"id", QString(32, 'a')}, {"name", "Phone"}};
        QCOMPARE(HostManager::parsePairings({{"pairings", QJsonArray{row}}}).size(), 1);
        QVERIFY_EXCEPTION_THROWN(HostManager::parsePairings({{"pairings", QJsonArray{row, row}}}), Error);
        const QJsonObject sameName{{"id", QString(32, 'b')}, {"name", " phone "}};
        const QJsonObject other{{"id", QString(32, 'c')}, {"name", "Other"}};
        const auto pending = HostManager::parsePairings({{"pairings", QJsonArray{row, sameName, other}}});
        QVERIFY(pending[0].toObject()["ambiguous_name"].toBool());
        QVERIFY(pending[1].toObject()["ambiguous_name"].toBool());
        QVERIFY(!pending[2].toObject()["ambiguous_name"].toBool());
        const QJsonObject caseAlias{{"id", QString(32, 'A')}, {"name", "Other"}};
        QVERIFY_EXCEPTION_THROWN(HostManager::parsePairings({{"pairings", QJsonArray{row, caseAlias}}}), Error);
        const QJsonObject client{{"uuid", "a4679934-4b4d-4b94-a1ec-3da0b9c1d50"}, {"name", "Phone"}};
        QVERIFY_EXCEPTION_THROWN(HostManager::parseClients({{"named_certs", QJsonArray{client, client}}}),
                                 Error);
        const QJsonObject alias{{"uuid", client["uuid"].toString().toUpper()}, {"name", "Other"}};
        QVERIFY_EXCEPTION_THROWN(HostManager::parseClients({{"named_certs", QJsonArray{client, alias}}}), Error);
    }
    void temporaryAccessRejectsStaleOrUnknownRows() {
        const QString uuid = "12345678-abcd-4ABC-8333-4444aaaaaaaa";
        QTemporaryDir directory;
        const auto certificate = directory.filePath("public.pem");
        QProcess openssl;
        openssl.start("/usr/bin/openssl", {"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
            "-days", "1", "-config", "/dev/null", "-subj", "/CN=isolated-qt-check", "-keyout", "/dev/null", "-out", certificate});
        QVERIFY(openssl.waitForFinished(8000));
        QCOMPARE(openssl.exitCode(), 0);
        QFile file(certificate); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto pem = file.readAll();
        const auto leaf = QString::fromLatin1(QSslCertificate(pem).digest(QCryptographicHash::Sha256).toHex());
        QCOMPARE(leaf.size(), 64);
        const QJsonObject owned{{"uuid", uuid}, {"name", "Desk"}, {"cert", QString::fromLatin1(pem)}};
        const auto store = [](const QJsonArray &rows) { return QJsonObject{{"root", QJsonObject{{"named_devices", rows}}}}; };
        QJsonObject row{{"uuid", uuid}, {"name", "Desk"}, {"enabled", true}};
        const auto matches = [&](const QJsonObject &candidate, QJsonValue status = true) {
            auto rows = HostManager::parseClients({{"status", status}, {"named_certs", QJsonArray{candidate}}});
            return HostManager::matchesClientAccess(HostManager::bindClientCertificates(rows, store({owned})), uuid, "Desk", true, leaf);
        };
        QVERIFY(matches(row));
        QVERIFY(!matches(row, QJsonValue()) && !matches(row, "true"));
        for (const auto &value : QList<QJsonValue>{false, "true", 1, QJsonValue()}) {
            auto changed = row; changed["enabled"] = value; QVERIFY(!matches(changed));
        }
        auto changed = row; changed.remove("enabled"); QVERIFY(!matches(changed));
        changed = row; changed["name"] = " Desk "; QVERIFY(!matches(changed));
        changed["name"] = "\u202e";
        const auto unsafe = HostManager::parseClients({{"status", true}, {"named_certs", QJsonArray{changed}}});
        QVERIFY(!HostManager::matchesClientAccess(unsafe, uuid, "\u202e", true, leaf));
        changed = row; changed["uuid"] = uuid.toLower(); QVERIFY(!matches(changed));
        changed["uuid"] = "aaaaaaaa-1111-4222-8333-4444aaaaaaaa"; changed["name"] = " DESK ";
        const auto duplicate = HostManager::parseClients({{"status", true}, {"named_certs", QJsonArray{row, changed}}});
        QVERIFY(!HostManager::matchesClientAccess(duplicate, uuid, "Desk", true, leaf));
        changed["name"] = "Travel";
        auto second = owned; second["uuid"] = changed["uuid"]; second["name"] = "Travel";
        auto rows = HostManager::parseClients({{"status", true}, {"named_certs", QJsonArray{row,changed}}});
        rows = HostManager::bindClientCertificates(rows, store({owned,second}));
        QVERIFY(!HostManager::matchesClientAccess(rows, uuid, "Desk", true, leaf));
        const auto single = HostManager::parseClients({{"status", true}, {"named_certs", QJsonArray{row}}});
        QVERIFY(!HostManager::matchesClientAccess(HostManager::bindClientCertificates(single, {}), uuid, "Desk", true, leaf));
        QVERIFY(!HostManager::matchesClientAccess(HostManager::bindClientCertificates(single, store({owned})), uuid, "Desk", true, QString(64,'0')));
        const auto engine = directory.filePath("sunshine");
        QVERIFY(QDir().mkdir(engine));
        QVERIFY(QFile::setPermissions(engine, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto state = engine + "/sunshine_state.json";
        write(state, QJsonDocument(store({owned})).toJson());
        QCOMPARE(HostManager::clientBindingState(directory.path()), store({owned}));
        QVERIFY(QFile::setPermissions(state, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup));
        QVERIFY_EXCEPTION_THROWN(HostManager::clientBindingState(directory.path()), Error);
        QVERIFY(QFile::remove(state));
        QVERIFY(QFile::link(certificate, state));
        QVERIFY_EXCEPTION_THROWN(HostManager::clientBindingState(directory.path()), Error);
    }
};

int main(int argc, char **argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--native-host-child") {
        ::umask(0077);
        return superviseNative(argc - 2, argv + 2);
    }
    QCoreApplication application(argc, argv);
    HostManagerTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "hostmanager-tests.moc"
