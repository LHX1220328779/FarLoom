#include "sessionnative.h"
#include "studiosession.h"
#include "../console/process.h"
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

using namespace FarLoom;
namespace {
QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
class Library {
public:
    Library() {
        qputenv("FARLOOM_TEST_TRACE", trace.toUtf8());
        qputenv("FARLOOM_TEST_SCENARIO", "stream");
    }
    void add(const QString &uuid = "fixture-host", const QString &decoder = {}) {
        QJsonObject record{{"address","work.local"},{"name","Work"},{"native_host_uuid",uuid}};
        if (!decoder.isEmpty()) {
            auto settings = Settings::profile("balanced").record;
            settings["decoder"] = decoder;
            record["settings"] = settings;
        }
        store.add(Device::fromRecord(record));
    }
    QTemporaryDir temporary;
    QString path = temporary.filePath("devices.json"), trace = temporary.filePath("actions");
    DeviceStore store{path};
};
int probe(bool valid) {
    const auto expected = QString("/opt/farloom/bin/moonlight");
    if (StudioNative::executable() != (valid ? expected : QString{})) return 3;
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--native-child",expected,"capabilities","--request-id","studio-probe"});
    if (!child.waitForFinished(10000) || child.exitStatus() != QProcess::NormalExit) return 4;
    if (!valid) return child.exitCode() == 126 && child.readAllStandardOutput().isEmpty() ? 0 : 5;
    if (child.exitCode() != 0) return 6;
    try {
        const auto record = eventRecord(child.readAllStandardOutput().trimmed(), "studio-probe");
        validateCapabilities(record); return record["pair_host"] == true ? 0 : 7;
    } catch (const Error &) { return 8; }
}
int continueFixture(QCoreApplication &application, QFile &output, QJsonObject frame, const QByteArray &mode) {
    QFile input;
    if (!input.open(STDIN_FILENO,QIODevice::ReadOnly | QIODevice::Unbuffered)) return 125;
    const QJsonObject envelope{{"protocol",frame["protocol"]},{"protocol_version",frame["protocol_version"]},
        {"request_id",frame["request_id"]},{"host_uuid",frame["host_uuid"]},{"app_id",frame["app_id"]}};
    auto publish = [&output,&application](const QJsonObject &event) {
        const auto record = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
        if (output.write(record) != record.size() || !output.flush()) application.exit(125);
    };
    QTimer statistics;
    if (mode == "metrics") {
        frame["state"] = "statistics";
        QObject::connect(&statistics,&QTimer::timeout,&application,[&] { publish(frame); });
        statistics.start(100);
    }
    QSocketNotifier control(STDIN_FILENO,QSocketNotifier::Read);
    QJsonObject confirmed{{"percent",100},{"encoderKbps",62988}};
    if (mode.startsWith("auto")) {
        confirmed["encoderKbps"] = 14000;
        if (mode == "auto" || mode.startsWith("auto-off-timeout")) confirmed["autoBitrate"] = false;
        else confirmed = {};
    }
    QObject::connect(&control,&QSocketNotifier::activated,&application,[&] {
        const auto request = QJsonDocument::fromJson(input.readLine(4096)).object();
        const auto command = request["command"].toString(), id = request["control_id"].toString();
        if (request["request_id"] != envelope["request_id"] || id.isEmpty()) { application.exit(125); return; }
        auto event = envelope;
        event["control_id"] = id;
        if (command == "disconnect") {
            event["state"] = "disconnect_requested"; event["remote_app_quit_requested"] = false;
            publish(event);
            const bool packageTerminal = qEnvironmentVariableIsSet("STUDIO_FIXTURE_RECONFIGURE");
            event.remove("control_id"); event["state"] = packageTerminal ? "cancelled" : "disconnected"; publish(event);
            application.exit(packageTerminal ? 4 : 0); return;
        }
        if (command == "clipboard_paste") {
            if (request.size() != 3 || !mode.startsWith("clipboard-")) {
                application.exit(125); return;
            }
            const int status = mode.mid(sizeof("clipboard-") - 1).toInt();
            if (!status) return;
            event["state"] = "clipboard_result";
            event["control_id"] = "stale-request";
            event["status"] = status == 200 ? 404 : 200;
            publish(event);
            event["control_id"] = id;
            event["status"] = status;
            publish(event);
            return;
        }
        event["state"] = "tuning_result"; event["status"] = 200;
        if (command == "auto_rate_on" || command == "auto_rate_off") {
            if (mode == "auto" || mode.startsWith("auto-off-timeout")) {
                confirmed["autoBitrate"] = command == "auto_rate_on";
                if (mode.startsWith("auto-off-timeout")) {
                    if (command == "auto_rate_on") {
                        confirmed["hostAudio"] = true;
                    } else {
                        event["status"] = 408;
                        QJsonObject partial{{"autoBitrate",false}};
                        if (mode == "auto-off-timeout-with-audio") {
                            partial["hostAudio"] = false;
                            confirmed["hostAudio"] = false;
                        }
                        event["values"] = partial;
                        publish(event);
                        return;
                    }
                }
                event["values"] = confirmed;
                publish(event);
                if (command == "auto_rate_on") {
                    confirmed["percent"] = 80;
                    confirmed["encoderKbps"] = 11200;
                    auto update = envelope;
                    update["state"] = "tuning_update";
                    update["status"] = 200;
                    update["values"] = confirmed;
                    publish(update);
                }
            } else if (mode == "auto-unsupported") {
                event["status"] = 501;
                event["values"] = confirmed;
                publish(event);
            } else application.exit(125);
            return;
        }
        if (command == "set_rate" && request["percent"] == "50") confirmed = {{"percent",50},{"encoderKbps",31494}};
        else if (command == "set_rate" && request["percent"] == "100") event["status"] = 408;
        else if (command != "read_tuning") { application.exit(125); return; }
        event["values"] = event["status"] == 408 && mode == "timeout-empty" ? QJsonObject{} : confirmed;
        publish(event);
    });
    QTimer::singleShot(8000,&application,[&] { application.exit(125); });
    return application.exec();
}
int finishFixtureAt(int argc, char **argv, const QByteArray &state, const QByteArray &live) {
    QCoreApplication application(argc,argv);
    QProcess fixture;
    const auto arguments = application.arguments();
    const bool reconfigure = qEnvironmentVariableIsSet("STUDIO_FIXTURE_RECONFIGURE");
    const bool resuming = arguments.value(3) == "resume";
    const QStringList request = arguments.mid(4);
    const auto requestedResolution = request.value(request.indexOf("--resolution") + 1);
    const bool rejectQuality = reconfigure && resuming && qgetenv("STUDIO_FIXTURE_RECONFIGURE") == "restore" &&
        requestedResolution != "1920x1080";
    fixture.start("/program/fixture",arguments.mid(3));
    fixture.closeWriteChannel();
    if (!fixture.waitForFinished(2000) || fixture.exitStatus() != QProcess::NormalExit) return 125;
    QFile output;
    if (!output.open(stdout,QIODevice::WriteOnly)) return 125;
    for (const auto &line : fixture.readAllStandardOutput().split('\n')) {
        if (line.isEmpty()) continue;
        auto event = QJsonDocument::fromJson(line).object();
        const auto stage = event["state"].toString().toUtf8();
        const auto result = qgetenv("STUDIO_FIXTURE_VIDEO");
        if (stage == "resumed" && reconfigure) {
            if (!request.contains("--resume-only")) return 126;
            const QStringList dimensions = requestedResolution.split('x');
            if (dimensions.size() != 2) return 126;
            auto requested = event["requested"].toObject();
            auto negotiated = event["negotiated"].toObject();
            requested["width"] = negotiated["width"] = dimensions[0].toInt();
            requested["height"] = negotiated["height"] = dimensions[1].toInt();
            requested["fps"] = request.value(request.indexOf("--fps") + 1).toInt();
            event["requested"] = requested;
            event["negotiated"] = negotiated;
            if (rejectQuality) return 7;
        }
        if (stage == "streaming" && !result.isEmpty()) {
            auto requested = event["requested"].toObject();
            requested["video_codec"] = qgetenv("STUDIO_FIXTURE_CODEC") == "HEVC" ? "hevc" : "h264";
            event["requested"] = requested;
            auto negotiated = event["negotiated"].toObject();
            const bool hevc = result == "hevc" || result == "hevc-software";
            negotiated["codec"] = hevc ? "hevc" : "h264";
            negotiated["video_format"] = hevc ? 0x0100 : 0x0001;
            negotiated["hardware_decoder"] = !result.endsWith("-software");
            event["negotiated"] = negotiated;
        }
        const auto record = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
        if (output.write(record) != record.size() || !output.flush()) return 125;
        if ((stage == "streaming" || (stage == "resumed" && reconfigure)) && !live.isEmpty())
            return continueFixture(application,output,event,live);
        if (stage == state) return 7;
        if (stage == "inspected" && result == "unavailable") {
            QJsonObject failure{{"protocol",event["protocol"]},{"protocol_version",event["protocol_version"]},
                {"request_id",event["request_id"]},{"host_uuid",event["host_uuid"]},{"app_id",1},
                {"state","failed"},{"error","Hardware decoding unavailable"}};
            const auto failed = QJsonDocument(failure).toJson(QJsonDocument::Compact) + '\n';
            return output.write(failed) == failed.size() && output.flush() ? 7 : 125;
        }
        if (stage == "inspected" && state == "connected") {
            for (const auto &field : event.keys())
                if (!QStringList{"protocol","protocol_version","request_id","host_uuid"}.contains(field)) event.remove(field);
            event["state"] = "connected";
            event["app_id"] = 1;
            const auto connected = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
            return output.write(connected) == connected.size() && output.flush() ? 7 : 125;
        }
    }
    return 125;
}
}

class SessionTests final : public QObject {
    Q_OBJECT
private slots:
    void cleanup() {
        qunsetenv("STUDIO_FIXTURE_DECODER"); qunsetenv("STUDIO_FIXTURE_END_AT"); qunsetenv("STUDIO_FIXTURE_CHECK_PROFILE");
        qunsetenv("STUDIO_FIXTURE_AUTO_BITRATE_FLOOR");
        qunsetenv("FARLOOM_DESKTOP_CODEC_AB"); qunsetenv("STUDIO_FIXTURE_CODEC"); qunsetenv("STUDIO_FIXTURE_VIDEO");
        qunsetenv("STUDIO_FIXTURE_LIVE");
        qunsetenv("STUDIO_FIXTURE_RECONFIGURE");
    }
    void demoAndOpeningDoNothing() {
        Library lib;
        StudioModel model(lib.path, true);
        StudioSession flow(model, false);
        flow.reset(); flow.inspect(); flow.pair("work","work.local",false); flow.launch(0); flow.retry();
        QVERIFY(!flow.busy() && flow.apps().isEmpty() && flow.pin().isEmpty());
        QVERIFY(!QFile::exists(lib.trace) && !QFile::exists(lib.path));
        StudioModel real(lib.path); StudioSession idle(real, false); idle.reset();
        QVERIFY(!QFile::exists(lib.trace) && !QFile::exists(lib.path));
    }
    void pairingFailureCanBeCorrectedOrDismissed() {
        Library lib; StudioModel model(lib.path); StudioSession flow(model, false);
        QVERIFY(!flow.failed());
        flow.pair("Work", "invalid address", false);
        QVERIFY(flow.failed() && !flow.busy() && !flow.detail().isEmpty());
        QVERIFY(!QFile::exists(lib.trace) && !QFile::exists(lib.path));
        flow.reset();
        QVERIFY(!flow.failed() && flow.detail().isEmpty());
        qputenv("FARLOOM_TEST_SCENARIO", "untrusted");
        flow.pair("Work", "work.local", true);
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(), 4000);
        QVERIFY(flow.failed() && !flow.deviceSaved() && !flow.detail().isEmpty());
        QVERIFY(!QFile::exists(lib.path));
        qputenv("FARLOOM_TEST_SCENARIO", "pair-ok");
        flow.pair("Work", "work.local", false);
        QVERIFY(flow.busy() && !flow.failed());
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(), 4000);
        QVERIFY(!flow.failed() && flow.deviceSaved());
        QCOMPARE(lib.store.devices().size(), 1);
        QCOMPARE(read(lib.trace), "capabilities\ninspect\ncapabilities\npair-host\ninspect\n");
    }
    void pairRequiresMatchingCertificateAndPostInspection() {
        for (const auto *scenario : {"pair-changed", "pair-ok", "cancel-at-pin"}) {
            Library lib;
            StudioModel model(lib.path); StudioSession flow(model, false);
            const bool cancel = QByteArray(scenario) == "cancel-at-pin", success = QByteArray(scenario) == "pair-ok";
            qputenv("FARLOOM_TEST_SCENARIO", scenario);
            bool sawPin = false, clearedAtCancel = false;
            connect(&flow,&StudioSession::changed,&flow,[&] {
                if (flow.pin().isEmpty()) return;
                sawPin = true;
                if (cancel) { flow.cancel(); clearedAtCancel = flow.pin().isEmpty(); }
            });
            flow.pair("Work","work.local",false);
            QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            QCOMPARE(flow.deviceSaved(),success);
            QVERIFY(sawPin && flow.pin().isEmpty()); if (cancel) QVERIFY(clearedAtCancel);
            QCOMPARE(lib.store.devices().size(), success ? 1 : 0);
            QCOMPARE(read(lib.trace), success ? "capabilities\npair-host\ninspect\n" : "capabilities\npair-host\n");
            if (!success) { QVERIFY(!QFile::exists(lib.path)); continue; }
            QCOMPARE(model.selectedIndex(),0);
            const auto stored = lib.store.devices().first();
            QCOMPARE(stored.record["native_host_uuid"].toString(), QString("fixture-host"));
            QCOMPARE(stored.settings.number("bitrate_kbps"),20000);
            QVERIFY(!read(lib.path).contains("1234") && !read(lib.path).contains("certificate"));
            const auto saved = read(lib.path), trace = read(lib.trace);
            flow.pair("Duplicate","work.local",false);
            QVERIFY(flow.deviceSaved() && !flow.failed() && !flow.busy());
            QCOMPARE(model.selectedIndex(),0);
            QCOMPARE(read(lib.path),saved);
            QCOMPARE(read(lib.trace),trace);
        }
    }
    void importRejectsRevokedTrustWithoutWrites() {
        Library lib; StudioModel model(lib.path); StudioSession flow(model, false);
        qputenv("FARLOOM_TEST_SCENARIO","untrusted");
        flow.pair("Work","work.local",true);
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QVERIFY(!QFile::exists(lib.path)); QCOMPARE(read(lib.trace),"capabilities\ninspect\n");
        qputenv("FARLOOM_TEST_SCENARIO","stream");
        flow.pair("Work","work.local",true); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QCOMPARE(lib.store.devices().size(),1); QVERIFY(!read(lib.trace).contains("pair-host"));
    }
    void staleIdentityOrCatalogNeverLaunch() {
        Library lib; lib.add("different"); StudioModel model(lib.path); StudioSession flow(model, false);
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000); QVERIFY(flow.apps().isEmpty());
        lib.store.remove(lib.store.devices().first()); lib.add(); QVERIFY(model.refresh());
        qputenv("FARLOOM_TEST_SCENARIO","catalog"); flow.inspect();
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000); QCOMPARE(flow.apps(),QStringList({"Desktop","Office"}));
        qputenv("FARLOOM_TEST_SCENARIO","stream"); flow.launch(1);
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000); QVERIFY(flow.retryable() && !flow.rendered());
        QVERIFY(!read(lib.trace).contains("start\n"));
        lib.store.remove(lib.store.devices().first()); const auto before = read(lib.trace); flow.retry();
        QVERIFY(!flow.busy() && !flow.retryable()); QCOMPARE(read(lib.trace),before);
    }
    void retryRequiresAuthenticationAndRenderedEvidence() {
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model, false);
        flow.inspect(); QVERIFY(!model.beginEdit() && !model.refresh() && !model.selectDevice(0));
        QTRY_COMPARE_WITH_TIMEOUT(flow.apps().size(),1,4000);
        qputenv("FARLOOM_TEST_SCENARIO","untrusted"); flow.launch(0);
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000); QVERIFY(flow.retryable() && !flow.rendered() && !flow.softwareRetryAvailable());
        const auto denied = read(lib.trace); flow.retryWithSoftware(); QCOMPARE(read(lib.trace),denied);
        qputenv("FARLOOM_TEST_SCENARIO","stream"); flow.retry();
        QVERIFY(flow.busy() && !flow.rendered()); QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000);
        flow.requestExit(); QVERIFY(flow.exitRequested()); flow.answerExit(false); QVERIFY(flow.rendered());
        QSignalSpy quit(&flow,&StudioSession::safeToQuit);
        flow.requestExit(); flow.answerExit(true);
        QTRY_COMPARE_WITH_TIMEOUT(quit.size(),1,4000); QVERIFY(!flow.busy() && !flow.rendered());
        QCOMPARE(read(lib.trace),"capabilities\ninspect\ncapabilities\ninspect\ncapabilities\ninspect\nstart\n");
        QVERIFY(model.beginEdit());
    }
    void activeSessionRequiresExplicitConsentAndReinspection() {
        for (const bool accept : {false,true}) {
            Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model, false);
            qputenv("FARLOOM_TEST_SCENARIO","busy"); flow.inspect();
            QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000); flow.launch(0);
            QTRY_VERIFY_WITH_TIMEOUT(flow.confirmResume(),4000); QVERIFY(!flow.rendered());
            QVERIFY(!read(lib.trace).contains("resume\n")); flow.resume(accept);
            if (accept) { QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000); flow.cancel(); }
            QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            QCOMPARE(read(lib.trace).count("resume\n"),accept ? 1 : 0);
            QCOMPARE(read(lib.trace).count("inspect\n"),accept ? 3 : 2);
        }
    }
    void changeSessionQualityOnlyResumesTheAuthenticatedApplication() {
        for (const auto *mode : {"success", "restore", "inactive", "cancel"}) {
            Library lib;
            StudioModel model(lib.path);
            StudioSession flow(model, false);
            QSignalSpy ended(&flow, &StudioSession::accountFinished);
            qputenv("STUDIO_FIXTURE_LIVE", "metrics");
            qputenv("STUDIO_FIXTURE_RECONFIGURE", mode);
            const QJsonObject remote{{"address","work.local"},{"name","Work"},{"uuid","fixture-host"}};
            const QJsonObject original{{"width",1920},{"height",1080},{"fps",60},{"bitrateKbps",18000},{"hostAudio",false},
                {"autoBitrate",false},{"autoBitrateFloorKbps",4000}};
            QVERIFY(flow.connectAccount(remote, lib.temporary.path(), original, true));
            QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(), 4000);
            QCOMPARE(flow.activeQuality(), original);
            auto quality = original;
            quality["width"] = 2560;
            quality["height"] = 1440;
            quality["fps"] = 120;
            if (QByteArray(mode) != "inactive") qputenv("FARLOOM_TEST_SCENARIO", "busy");
            QVERIFY(flow.changeQuality(quality));
            QVERIFY(flow.reconfiguring());
            QVERIFY(!model.beginEdit());
            QCOMPARE(flow.activeQuality(), original);
            if (QByteArray(mode) == "cancel") flow.cancel();
            QTRY_VERIFY_WITH_TIMEOUT(!flow.reconfiguring(), 4000);
            const auto trace = read(lib.trace);
            QCOMPARE(trace.count("start\n"), 1);
            if (QByteArray(mode) == "inactive" || QByteArray(mode) == "cancel") {
                QVERIFY(!flow.busy() && !flow.rendered());
                QVERIFY(!trace.contains("resume\n"));
            } else {
                QVERIFY(flow.accountSession() && flow.rendered() && !flow.confirmResume());
                QCOMPARE(ended.size(), 0);
                const bool restored = QByteArray(mode) == "restore";
                QCOMPARE(flow.activeQuality(), restored ? original : quality);
                QCOMPARE(flow.qualityChangeError().isEmpty(), !restored);
                QCOMPARE(trace.count("resume\n"), restored ? 2 : 1);
                QCOMPARE(trace.count("inspect\n"), restored ? 5 : 3);
                flow.cancel();
            }
            QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 4000);
            QVERIFY(!QFile::exists(lib.path));
        }
    }
    void diagnosticsDoNotGateVerifiedRendering() {
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model, false);
        qputenv("STUDIO_FIXTURE_LIVE","metrics");
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(), 4000);
        flow.launch(0);
        QTRY_COMPARE_WITH_TIMEOUT(flow.title(), QString("正在串流"), 4000);
        QVERIFY(flow.rendered() && flow.firstRenderSample()["rendered_frames"].toInt() > 0);
        QVERIFY(flow.detail().isEmpty() && flow.tuningState()["sample"].toObject().isEmpty());
        flow.setLiveMetrics(true);
        QTRY_VERIFY_WITH_TIMEOUT(flow.detail().contains("fps"), 4000);
        QCOMPARE(flow.tuningState()["sample"].toObject()["fps"].toInt(),60);
        flow.setLiveMetrics(false);
        QVERIFY(flow.detail().isEmpty() && flow.tuningState()["sample"].toObject().isEmpty() && flow.rendered());
        flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(), 4000);
        QVERIFY(!flow.rendered());
    }
    void clipboardRequiresRenderedSessionAndMatchingResult_data() {
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<QString>("expected");
        QTest::newRow("queued") << QByteArray("clipboard-200") << QString("queued");
        QTest::newRow("empty") << QByteArray("clipboard-404") << QString("empty");
        QTest::newRow("invalid") << QByteArray("clipboard-422") << QString("invalid");
        QTest::newRow("timeout") << QByteArray("clipboard-timeout") << QString("unavailable");
    }
    void clipboardRequiresRenderedSessionAndMatchingResult() {
        QFETCH(QByteArray, mode);
        QFETCH(QString, expected);
        QStringList statuses;
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
        qputenv("STUDIO_FIXTURE_LIVE",mode);
        QVERIFY(!flow.pasteClipboard());
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        flow.launch(0);
        QVERIFY(!flow.pasteClipboard());
        QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000);
        connect(&flow, &StudioSession::changed, &flow, [&] {
            const auto status = flow.clipboardStatus();
            if (!status.isEmpty() && (statuses.isEmpty() || statuses.constLast() != status))
                statuses.append(status);
        });
        QVERIFY(flow.pasteClipboard());
        QCOMPARE(flow.clipboardStatus(),QString("sending"));
        QVERIFY(!flow.pasteClipboard());
        QTRY_COMPARE_WITH_TIMEOUT(flow.clipboardStatus(),expected,5500);
        const QStringList expectedStatuses{"sending", expected};
        QCOMPARE(statuses,expectedStatuses);
        QVERIFY(flow.rendered() && !flow.failed());
        flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QVERIFY(flow.clipboardStatus().isEmpty() && !flow.pasteClipboard());
    }
    void bitrateTimeoutPreservesConfirmedSessionTuning() {
        for (const auto *mode : {"timeout-confirmed","timeout-empty"}) {
            Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
            qputenv("STUDIO_FIXTURE_LIVE",mode);
            flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000);
            const auto quality = flow.activeQuality();
            const auto saved = read(lib.path), trace = read(lib.trace);
            const QJsonObject initial{{"percent",100},{"encoderKbps",62988}};
            const QJsonObject reduced{{"percent",50},{"encoderKbps",31494}};
            const auto values = [&] { return flow.tuningState()["values"].toObject(); };
            const auto pending = [&] { return flow.tuningState()["pending"].toString(); };
            const auto error = [&] { return flow.tuningState()["error"].toString(); };
            QVERIFY(flow.tune("read_tuning"));
            QTRY_COMPARE_WITH_TIMEOUT(values(),initial,4000);
            QVERIFY(flow.tune("set_rate",50));
            QCOMPARE(pending(),QString("set_rate")); QCOMPARE(values(),initial);
            QTRY_COMPARE_WITH_TIMEOUT(values(),reduced,4000);
            QVERIFY(flow.tune("set_rate",100));
            QCOMPARE(pending(),QString("set_rate")); QCOMPARE(values(),reduced);
            QTRY_VERIFY_WITH_TIMEOUT(!error().isEmpty(),4000);
            QVERIFY(pending().isEmpty() && flow.rendered() && !flow.failed());
            QCOMPARE(values(),reduced);
            QCOMPARE(flow.activeQuality(),quality);
            QCOMPARE(read(lib.path),saved);
            QCOMPARE(read(lib.trace),trace);
            QVERIFY(flow.tune("read_tuning"));
            QTRY_VERIFY_WITH_TIMEOUT(pending().isEmpty() && error().isEmpty(),4000);
            QCOMPARE(values(),reduced);
            flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        }
    }
    void savedAutomaticBitrateStartsAfterFirstRender() {
        for (const auto *mode : {"auto","auto-unsupported"}) {
            Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
            QVERIFY(model.beginEdit());
            auto draft = QJsonObject::fromVariantMap(model.quality());
            draft["autoBitrate"] = true;
            draft["autoBitrateFloorKbps"] = 10000;
            QVERIFY(model.applyQuality(draft));
            const auto saved = read(lib.path);
            const auto quality = model.quality();
            qputenv("STUDIO_FIXTURE_LIVE",mode);
            qputenv("STUDIO_FIXTURE_AUTO_BITRATE_FLOOR","10000");
            flow.connectDesktop();
            QTRY_VERIFY_WITH_TIMEOUT(flow.rendered() && flow.tuningState()["read"].toBool()
                && flow.tuningState()["pending"].toString().isEmpty(),4000);
            const auto values = [&] { return flow.tuningState()["values"].toObject(); };
            if (QByteArray(mode) == "auto") {
                QTRY_COMPARE_WITH_TIMEOUT(values()["encoderKbps"].toInt(),11200,4000);
                QVERIFY(values()["autoBitrate"] == true && !flow.tune("set_rate",100));
                QVERIFY(flow.tune("auto_rate_off"));
                QTRY_VERIFY_WITH_TIMEOUT(values()["autoBitrate"] == false,4000);
                QCOMPARE(values()["percent"].toInt(),80);
                QCOMPARE(values()["encoderKbps"].toInt(),11200);
            } else {
                QVERIFY(!values().contains("autoBitrate"));
                QVERIFY(!flow.tuningState()["error"].toString().isEmpty());
            }
            QVERIFY(flow.activeQuality()["autoBitrate"] == true && !flow.failed());
            QCOMPARE(flow.activeQuality()["autoBitrateFloorKbps"].toInt(),10000);
            QCOMPARE(model.quality(),quality);
            QCOMPARE(read(lib.path),saved);
            QCOMPARE(read(lib.trace),"capabilities\ninspect\nstart\n");
            flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        }
    }
    void automaticBitrateOffTimeoutLeavesTargetUnknownUntilReadback() {
        for (const bool reportsAudio : {false,true}) {
            Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
            QVERIFY(model.beginEdit() && model.setAutoBitrate(true) && model.saveEdit());
            const auto saved = read(lib.path);
            qputenv("STUDIO_FIXTURE_LIVE",reportsAudio ? "auto-off-timeout-with-audio" : "auto-off-timeout");
            flow.connectDesktop();
            const auto values = [&] { return flow.tuningState()["values"].toObject(); };
            QTRY_COMPARE_WITH_TIMEOUT(values()["encoderKbps"].toInt(),11200,4000);
            QVERIFY(flow.rendered() && values()["autoBitrate"] == true && values()["hostAudio"] == true);
            QVERIFY(flow.tune("auto_rate_off"));
            QTRY_VERIFY_WITH_TIMEOUT(values()["autoBitrate"] == false,4000);
            QVERIFY(!values().contains("percent") && !values().contains("encoderKbps"));
            QVERIFY(values()["hostAudio"].isBool());
            QCOMPARE(values()["hostAudio"].toBool(),!reportsAudio);
            QVERIFY(!flow.tuningState()["error"].toString().isEmpty() && !flow.tune("set_rate",100));
            QVERIFY(flow.tune("read_tuning"));
            QTRY_COMPARE_WITH_TIMEOUT(values()["encoderKbps"].toInt(),11200,4000);
            QVERIFY(flow.tuningState()["error"].toString().isEmpty() && flow.rendered() && !flow.failed());
            QVERIFY(values()["autoBitrate"] == false && flow.activeQuality()["autoBitrate"] == true);
            QCOMPARE(read(lib.path),saved);
            QCOMPARE(read(lib.trace),"capabilities\ninspect\nstart\n");
            flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        }
    }
    void optionalSoftwareDecoderStaysLocalAndRequiresNewConsent() {
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model, false);
        const auto saved = read(lib.path);
        flow.setSoftwareDecoder(true); QVERIFY(!flow.softwareDecoder());
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        flow.setSoftwareDecoder(true); QVERIFY(flow.softwareDecoder());
        flow.setSoftwareDecoder(false); QVERIFY(!flow.softwareDecoder());
        flow.setSoftwareDecoder(true); qputenv("STUDIO_FIXTURE_DECODER","software");
        qputenv("FARLOOM_TEST_SCENARIO","busy"); flow.launch(0);
        flow.setSoftwareDecoder(false); QVERIFY(flow.softwareDecoder());
        QTRY_VERIFY_WITH_TIMEOUT(flow.confirmResume(),4000); flow.resume(false);
        QVERIFY(!flow.busy() && !read(lib.trace).contains("resume\n")); QCOMPARE(read(lib.path),saved);
        flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(flow.confirmResume(),4000); flow.resume(true);
        QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000); flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QCOMPARE(read(lib.path),saved); flow.reset(); QVERIFY(!flow.softwareDecoder());
        qunsetenv("STUDIO_FIXTURE_DECODER");
    }
    void softwareRecoveryNeedsVerifiedEarlyExitAndFreshConsent() {
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
        const auto saved = read(lib.path);
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        qputenv("STUDIO_FIXTURE_CHECK_PROFILE","1"); qputenv("STUDIO_FIXTURE_END_AT","inspected");
        flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QVERIFY(flow.retryable() && flow.softwareRetryAvailable() && !flow.softwareDecoder());
        QVERIFY(flow.detail().contains("确认首帧前退出")); QCOMPARE(read(lib.trace).count("start\n"),1);
        QCOMPARE(read(lib.path),saved); qunsetenv("STUDIO_FIXTURE_END_AT");
        qputenv("FARLOOM_TEST_SCENARIO","busy"); qputenv("STUDIO_FIXTURE_DECODER","software");
        flow.retryWithSoftware(); QTRY_VERIFY_WITH_TIMEOUT(flow.confirmResume(),4000);
        QVERIFY(!flow.rendered() && !flow.softwareRetryAvailable() && !read(lib.trace).contains("resume\n"));
        flow.resume(false); QVERIFY(!flow.busy() && !flow.softwareRetryAvailable());
        flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(flow.confirmResume(),4000); flow.resume(true);
        QTRY_VERIFY_WITH_TIMEOUT(flow.rendered(),4000); flow.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        QVERIFY(!flow.softwareRetryAvailable()); QCOMPARE(read(lib.trace).count("resume\n"),1); QCOMPARE(read(lib.path),saved);
        flow.reset(); QVERIFY(!flow.softwareDecoder());
    }
    void unverifiedOrAlreadyRenderedExitDoesNotOfferSoftware() {
        for (const auto *state : {"inspecting","streaming"}) {
            Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
            flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            qputenv("STUDIO_FIXTURE_END_AT",state); flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            QVERIFY(flow.retryable() && !flow.softwareRetryAvailable() && !flow.detail().contains("确认首帧前"));
            const auto trace = read(lib.trace); flow.retryWithSoftware(); QCOMPARE(read(lib.trace),trace);
        }
    }
    void accountFailureDistinguishesTransportAndMissingPicture() {
        const QJsonObject remote{{"address","work.local"},{"name","Work"},{"uuid","fixture-host"}};
        const QJsonObject quality{{"width",1920},{"height",1080},{"fps",60},{"bitrateKbps",18000},{"hostAudio",false}};
        for (bool withCode : {false,true}) {
            for (const auto &stage : {QByteArray("inspected"),QByteArray("connected"),QByteArray("streaming")}) {
                Library lib;
                StudioModel model(lib.path);
                StudioSession flow(model,false);
                qputenv("STUDIO_FIXTURE_END_AT",stage);
                QSignalSpy ended(&flow,&StudioSession::accountFinished), diagnostics(&flow,&StudioSession::connectionDiagnostic);
                QVERIFY(flow.connectAccount(remote,lib.temporary.path(),quality,withCode));
                QTRY_COMPARE_WITH_TIMEOUT(ended.size(),1,4000);
                QVERIFY(flow.failed() && !flow.rendered() && !flow.retryable());
                QVERIFY(!flow.detail().contains("配对"));
                QCOMPARE(flow.detail().contains("未收到可显示的画面"),stage == "connected");
                QCOMPARE(flow.detail().contains("未能建立远程连接"),stage == "inspected");
                QCOMPARE(flow.detail().contains("远程连接已中断"),stage == "streaming");
                QCOMPARE(flow.detail().contains("若使用的是临时授权码，请向对方索取新码"),withCode);
                using Stage = Controller::Stage;
                using Outcome = Controller::Outcome;
                const auto expected = stage == "inspected" ? Stage::SessionVerified : stage == "connected" ? Stage::Connected : Stage::FirstRender;
                QVERIFY(!diagnostics.isEmpty());
                QCOMPARE(diagnostics.last()[0].value<Stage>(), expected);
                QCOMPARE(diagnostics.last()[1].value<Outcome>(), Outcome::ProcessExited);
            }
        }
    }
    void accountHardwareCodecComparison_data() {
        QTest::addColumn<QByteArray>("selection");
        QTest::addColumn<QByteArray>("codec");
        QTest::addColumn<QByteArray>("decoder");
        QTest::addColumn<QByteArray>("video");
        QTest::addColumn<bool>("accountPath");
        QTest::addColumn<bool>("withCode");
        QTest::addColumn<bool>("rendered");
        QTest::newRow("default") << QByteArray() << QByteArray("H.264") << QByteArray("auto") << QByteArray() << true << true << true;
        QTest::newRow("guest-h264") << QByteArray("h264") << QByteArray("H.264") << QByteArray("hardware") << QByteArray("h264") << true << true << true;
        QTest::newRow("guest-hevc") << QByteArray("hevc") << QByteArray("HEVC") << QByteArray("hardware") << QByteArray("hevc") << true << true << true;
        QTest::newRow("account-hevc") << QByteArray("hevc") << QByteArray("HEVC") << QByteArray("hardware") << QByteArray("hevc") << true << false << true;
        QTest::newRow("wrong-codec") << QByteArray("hevc") << QByteArray("HEVC") << QByteArray("hardware") << QByteArray("h264") << true << true << false;
        QTest::newRow("software-fallback") << QByteArray("hevc") << QByteArray("HEVC") << QByteArray("hardware") << QByteArray("hevc-software") << true << true << false;
        QTest::newRow("hardware-unavailable") << QByteArray("hevc") << QByteArray("HEVC") << QByteArray("hardware") << QByteArray("unavailable") << true << true << false;
        QTest::newRow("legacy-ignores-opt-in") << QByteArray("hevc") << QByteArray("H.264") << QByteArray("auto") << QByteArray() << false << false << true;
    }
    void accountHardwareCodecComparison() {
        QFETCH(QByteArray, selection);
        QFETCH(QByteArray, codec);
        QFETCH(QByteArray, decoder);
        QFETCH(QByteArray, video);
        QFETCH(bool, accountPath);
        QFETCH(bool, withCode);
        QFETCH(bool, rendered);
        Library lib;
        if (!accountPath) lib.add();
        const auto saved = read(lib.path);
        StudioModel model(lib.path);
        StudioSession flow(model,false);
        QSignalSpy diagnostics(&flow,&StudioSession::connectionDiagnostic);
        qputenv("FARLOOM_DESKTOP_CODEC_AB",selection);
        qputenv("STUDIO_FIXTURE_CODEC",codec);
        qputenv("STUDIO_FIXTURE_DECODER",decoder);
        qputenv("STUDIO_FIXTURE_VIDEO",video);
        qputenv("STUDIO_FIXTURE_END_AT","streaming");
        if (accountPath) {
            const QJsonObject remote{{"address","work.local"},{"name","Work"},{"uuid","fixture-host"}};
            const QJsonObject quality{{"width",1920},{"height",1080},{"fps",60},{"bitrateKbps",18000},{"hostAudio",false},
                {"autoBitrate",false},{"autoBitrateFloorKbps",10000}};
            qputenv("STUDIO_FIXTURE_AUTO_BITRATE_FLOOR","10000");
            QVERIFY(flow.connectAccount(remote,lib.temporary.path(),quality,withCode));
            QCOMPARE(flow.activeQuality(),quality);
        } else flow.connectDesktop();
        QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        using Stage = Controller::Stage;
        using Outcome = Controller::Outcome;
        QVERIFY(!diagnostics.isEmpty());
        QCOMPARE(diagnostics.last()[0].value<Stage>(),rendered ? Stage::FirstRender : Stage::SessionVerified);
        QCOMPARE(diagnostics.last()[1].value<Outcome>(),rendered ? Outcome::ProcessExited :
            video == "unavailable" ? Outcome::NativeFailed : Outcome::InvalidEvidence);
        QCOMPARE(read(lib.trace),"capabilities\ninspect\nstart\n");
        QVERIFY(!flow.softwareRetryAvailable());
        QCOMPARE(read(lib.path),saved);
    }
    void invalidAccountHardwareComparisonDoesNotStart() {
        Library lib;
        StudioModel model(lib.path);
        StudioSession flow(model,false);
        const QJsonObject remote{{"address","work.local"},{"name","Work"},{"uuid","fixture-host"}};
        qputenv("FARLOOM_DESKTOP_CODEC_AB","automatic");
        QVERIFY(!flow.connectAccount(remote,lib.temporary.path(),{},true));
        QVERIFY(flow.failed() && !flow.busy() && !flow.accountSession());
        QVERIFY(flow.detail().contains("h264 或 hevc"));
        QVERIFY(!QFile::exists(lib.trace) && !QFile::exists(lib.path));
    }
    void changedRecordRefusesSoftwareRetryBeforeStartingAChild() {
        Library lib; lib.add(); StudioModel model(lib.path); StudioSession flow(model,false);
        flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
        qputenv("STUDIO_FIXTURE_END_AT","inspected"); flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(flow.softwareRetryAvailable(),4000);
        const auto trace = read(lib.trace);
        lib.store.remove(lib.store.devices().first()); lib.add("another-host");
        flow.retryWithSoftware();
        QVERIFY(!flow.busy() && !flow.retryable() && !flow.softwareDecoder()); QCOMPARE(read(lib.trace),trace);
    }
    void explicitDecoderIsNotReplacedByRecovery() {
        for (const auto *decoder : {"hardware","software"}) {
            Library lib; lib.add("fixture-host",decoder); StudioModel model(lib.path); StudioSession flow(model,false);
            const auto saved = read(lib.path);
            flow.inspect(); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            QVERIFY(!flow.canChooseSoftware()); flow.setSoftwareDecoder(true); QVERIFY(!flow.softwareDecoder());
            qputenv("STUDIO_FIXTURE_DECODER",decoder); qputenv("STUDIO_FIXTURE_END_AT","inspected");
            flow.launch(0); QTRY_VERIFY_WITH_TIMEOUT(!flow.busy(),4000);
            QVERIFY(flow.retryable() && !flow.softwareRetryAvailable());
            QCOMPARE(read(lib.trace).count("start\n"),1); QCOMPARE(read(lib.path),saved);
        }
    }
};

int main(int argc, char **argv) {
    if (argc > 2 && QByteArray(argv[1]) == "--native-child") {
        if (QByteArray(argv[2]) == "/program/fixture") {
            const auto floor = qgetenv("FARLOOM_AUTO_BITRATE_FLOOR_KBPS");
            if (argc>3 && (QByteArray(argv[3]) == "start" || QByteArray(argv[3]) == "resume")) {
                const auto expectedFloor = qgetenv("STUDIO_FIXTURE_AUTO_BITRATE_FLOOR");
                if (floor != (expectedFloor.isEmpty() ? QByteArray("4000") : expectedFloor)) return 126;
                const QByteArray expected = qgetenv("STUDIO_FIXTURE_DECODER").isEmpty() ? "auto" : qgetenv("STUDIO_FIXTURE_DECODER");
                const QByteArray codec = qgetenv("STUDIO_FIXTURE_CODEC").isEmpty() ? "H.264" : qgetenv("STUDIO_FIXTURE_CODEC");
                bool decoderChecked = false, codecChecked = false;
                for (int index=4; index+1<argc; ++index) {
                    if (QByteArray(argv[index]) == "--video-decoder") decoderChecked = QByteArray(argv[index+1]) == expected;
                    if (QByteArray(argv[index]) == "--video-codec") codecChecked = QByteArray(argv[index+1]) == codec;
                }
                if (!decoderChecked || !codecChecked) return 126;
                if (qgetenv("STUDIO_FIXTURE_CHECK_PROFILE") == "1") {
                    QStringList arguments;
                    for (int index=4; index<argc; ++index) arguments.append(QString::fromLocal8Bit(argv[index]));
                    auto settings = Settings::profile("balanced");
                    settings.record["decoder"] = QString::fromLatin1(expected);
                    const auto start = arguments.indexOf("--resolution");
                    if (start < 0 || arguments.mid(start,settings.arguments().size()) != settings.arguments()) return 126;
                }
                const auto state = qgetenv("STUDIO_FIXTURE_END_AT");
                const auto live = qgetenv("STUDIO_FIXTURE_LIVE");
                if (!state.isEmpty() || !live.isEmpty()) return finishFixtureAt(argc,argv,state,live);
            } else if (!floor.isEmpty()) return 126;
            return superviseNative(argc-2, argv+2);
        }
        return StudioNative::supervised(argc-2, argv+2);
    }
    QCoreApplication app(argc,argv);
    if (argc == 2 && QByteArray(argv[1]) == "--pinned-capabilities") return probe(true);
    if (argc == 2 && QByteArray(argv[1]) == "--refuse-tamper") return probe(false);
    SessionTests tests;
    return QTest::qExec(&tests,argc,argv);
}
#include "session-tests.moc"
