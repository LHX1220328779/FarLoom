#include "controller.h"
#include "process.h"
#include <QtTest>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QTimer>
#include <signal.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

using namespace FarLoom;
namespace {
QJsonObject capabilities() {
    return {{"state","capabilities"},{"native_version","6.2.0"},{"commands",QJsonArray{"capabilities","inspect","start","resume"}},
        {"controls",QJsonArray{"cancel","disconnect"}},{"app_id_domain","signed-int32-nonzero"},
        {"control_transport","private-stdin-pipe-jsonl"},{"streaming_evidence","native-render-statistics"},
        {"start_by_id",true},{"app_name_guard",true},{"resume_only",true},{"authenticated_inspect",true},
        {"atomic_session_compare",false},{"remote_quit",false},{"pair_host",true}};
}
QJsonObject inspected(int current=0) {
    return {{"state","inspected"},{"host_uuid","fixture-host"},{"name","测试电脑"},{"current_app_id",current},
        {"paired",true},{"tls_pin_verified",true},{"host_state",current ? "busy" : "ready"},
        {"hidden_source","saved_native_client_preferences"},{"direct_launch_source","saved_native_client_preferences"},
        {"server_codec_modes_known",false},{"server_codec_modes",QJsonValue::Null},
        {"application_catalog",QJsonArray{QJsonObject{{"id",1},{"name","Desktop"},{"hdr",false},{"hidden",false},{"direct_launch",false}}}}};
}
QJsonObject video(const Settings &settings,QString state="streaming",int frames=60) {
    return {{"state",state},{"host_uuid","fixture-host"},{"app_id",1},
        {"negotiated",QJsonObject{{"width",settings.number("width")},{"height",settings.number("height")},
            {"codec","h264"},{"hardware_decoder",false},{"fps",QJsonValue::Null},{"fps_source","not_reported_by_protocol"},
            {"codec_source","rtsp_negotiation"},{"dimensions_source","decoded_avframe"},{"video_format",1}}},
        {"requested",QJsonObject{{"width",settings.number("width")},{"height",settings.number("height")},{"fps",settings.number("fps")},
            {"bitrate_kbps",settings.number("bitrate_kbps")},{"video_codec","h264"}}},
        {"rendered_frames",frames},{"render_fps",frames ? 60 : 0},{"received_fps",60},{"network_drop_pct",0},{"sample_duration_us",1000000}};
}
QJsonObject pipeline() {
    return {{"schema_version",1},{"sample_sequence",3},{"scope","native_event_window_not_end_to_end_or_scanout"},
        {"received_frames",62},{"decoded_frames",61},{"rendered_frames",60},{"expected_frames",63},
        {"network_dropped_frames",1},{"pacer_dropped_frames",1},{"render_call_mean_ms",1.2},{"host_processing_mean_ms",QJsonValue::Null}};
}
QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
Device device() { return Device::fromRecord({{"name","桌面"},{"address","desk.local"},{"profile","balanced"}}); }
QString arg(const QStringList &arguments,const QString &name) {return arguments.value(arguments.indexOf(name)+1);}
int fixture(QCoreApplication &application) {
    const auto arguments=application.arguments();const auto action=arguments[1];const auto token=arg(arguments,"--request-id");
    QFile marker(qEnvironmentVariable("FARLOOM_TEST_TRACE"));marker.open(QIODevice::WriteOnly|QIODevice::Append);marker.write(action.toUtf8()+'\n');marker.close();
    const auto scenario=qEnvironmentVariable("FARLOOM_TEST_SCENARIO");
    if(action=="inspect" && scenario=="stubborn-child") {
        const auto child=::fork();
        if(child==0){::signal(SIGTERM,SIG_IGN);for(;;)::pause();}
        QFile childFile(qEnvironmentVariable("FARLOOM_TEST_TRACE")+".child");childFile.open(QIODevice::WriteOnly);childFile.write(QByteArray::number(child));childFile.close();
        for(;;)::pause();
    }
    auto publish=[&](QJsonObject event){event["protocol"]="farloom-native";event["protocol_version"]=1;event["request_id"]=token;const auto bytes=json(event)+'\n';if(::write(STDOUT_FILENO,bytes.constData(),static_cast<size_t>(bytes.size()))!=bytes.size())::exit(5);};
    if(action=="capabilities"){publish(capabilities());return 0;}
    if(scenario=="long-error") {
        publish({{"state","failed"},{"error",QString("Connection unavailable. ").repeated(50)}});return 3;
    }
    if(action=="pair-host"){
        publish({{"state","pairing_pin"},{"pin","1234"},{"host_uuid","fixture-host"},{"host_verified",false}});
        publish({{"state","paired"},{"host_uuid",scenario=="pair-changed"?"other-host":"fixture-host"},{"paired",true},{"tls_pin_verified",true},
                 {"server_certificate_sha256",QString(64,'a')}});return 0;
    }
    publish({{"state","inspecting"},{"host_uuid","fixture-host"}});
    int current=scenario.startsWith("busy") ? 1 : 0;
    if(action=="resume")current=1;
    if(scenario=="busy-changed") { QFile trace(qEnvironmentVariable("FARLOOM_TEST_TRACE"));trace.open(QIODevice::ReadOnly);if(trace.readAll().count("inspect\n")>1)current=0; }
    auto snapshot=inspected(current);if(scenario=="untrusted")snapshot["tls_pin_verified"]=false;
    if(scenario=="catalog") {
        auto apps=snapshot["application_catalog"].toArray();
        apps.append(QJsonObject{{"id",19},{"name","Office"},{"hdr",false},{"hidden",false},{"direct_launch",false}});
        snapshot["application_catalog"]=apps;
    }
    publish(snapshot);if(action=="inspect")return 0;
    auto settings=Settings::profile("balanced");
    if (scenario.startsWith("diagnostic-")) {
        auto sessionEvent=[&](QJsonObject event) {event["host_uuid"]="fixture-host";event["app_id"]=1;publish(event);};
        sessionEvent({{"state","connecting"},{"operation",action}});
        sessionEvent({{"state","connecting"},{"stage","RTSP handshake"}});
        sessionEvent({{"state","connecting"},{"stage","RTSP handshake"}});
        if (scenario=="diagnostic-unknown") {
            sessionEvent({{"state","connecting"},{"stage","fixture-opaque-field"}});
            publish({{"state","failed"},{"stage","video stream establishment"},{"host_uuid","different-host"},{"app_id",1},
                {"error","fixture failure"}});
            return 3;
        }
        if (scenario=="diagnostic-rtsp") {
            sessionEvent({{"state","failed"},{"stage","RTSP handshake"},{"error_code",-77},{"error","fixture failure"}});
            return 3;
        }
        sessionEvent({{"state","connected"}});
        auto ready=video(settings,"video_ready");
        auto negotiated=ready["negotiated"].toObject();
        negotiated["width"]=QJsonValue::Null;
        negotiated["height"]=QJsonValue::Null;
        negotiated["dimensions_source"]="not_yet_observed";
        ready["negotiated"]=negotiated;
        publish(ready);
        if (scenario=="diagnostic-bad-size") {
            auto picture=video(settings);
            negotiated=picture["negotiated"].toObject();
            negotiated["width"]=1280;
            picture["negotiated"]=negotiated;
            publish(picture);
            return 3;
        }
    }
    if (scenario!="diagnostic-wait") {
        auto frame = video(settings,action=="resume"?"resumed":"streaming");
        if (scenario == "metrics") frame["pipeline"] = pipeline();
        publish(frame);
    }
    QSocketNotifier input(STDIN_FILENO,QSocketNotifier::Read);
    QObject::connect(&input,&QSocketNotifier::activated,&application,[&] {
        char buffer[4096];const auto size=::read(STDIN_FILENO,buffer,sizeof(buffer));if(size<=0){application.exit(5);return;}
        const auto control=jsonObject(QByteArray(buffer,static_cast<int>(size)).trimmed());
        if(control["request_id"]!=token){application.exit(5);return;}
        if(control["command"]=="open_displays") {
            publish({{"state","display_picker"},{"host_uuid","fixture-host"},{"app_id",1}});
        }
        if(control["command"].toString().contains("display")) {
            const auto target=control["command"]=="switch_display" ? control["display_id"].toString() : "DP-1";
            const QJsonArray screens{QJsonObject{{"id","DP-1"},{"name","主屏"},{"index",0},{"current",target=="DP-1"},{"width",1920},{"height",1080}},
                QJsonObject{{"id","DP-2"},{"name","副屏"},{"index",1},{"current",target=="DP-2"},{"width",1920},{"height",1080}}};
            QJsonObject response{{"state","display_result"},{"host_uuid","fixture-host"},{"app_id",1},{"control_id",control["control_id"]},
                {"status",200},{"displays",screens}};
            if(scenario=="late-display"&&control["command"]=="read_displays")QTimer::singleShot(100,&application,[publish,response]{publish(response);});
            else publish(response);
            return;
        }
        if (scenario == "metrics") {
            const QByteArray summary = "INFO: FARLOOM_CUDA_SDL summary cuda_frames=60 copied=60 presented=60 fallback_frames=0 registrations=2 releases=2 failures=0 clean=1 cpu_frames=0 cpu_presented=0 requested=1 mode=1 width=1920 height=1080 cpu_nv12_presented=0 fallback_presented=0";
            QFile err;
            if (err.open(STDERR_FILENO,QIODevice::WriteOnly,QFileDevice::DontCloseHandle)) {
                err.write(QByteArray(1025,'x') + summary + '\n' + summary + " extra=1\n" + summary + '\n');
                err.flush();
            }
        }
        publish({{"state","disconnect_requested"},{"control_id",control["control_id"]},{"remote_app_quit_requested",false}});
        publish({{"state","disconnected"},{"host_uuid","fixture-host"},{"app_id",1},{"remote_app_quit_requested",false}});application.quit();
    });
    QTimer::singleShot(15000,&application,&QCoreApplication::quit);return application.exec();
}
int realController(QCoreApplication &application) {
    const auto arguments=application.arguments();
    const auto scenario=arguments.value(3);
    auto configured=device().record;configured["address"]="127.0.0.1";
    auto settings=Settings::profile("balanced").record;settings["decoder"]="software";configured["settings"]=settings;
    Controller controller(arguments.value(2));
    QJsonArray notices;int confirmations=0;bool finished=false;
    QObject::connect(&controller,&Controller::notice,&application,[&](const QString &title,const QString &detail,bool error){notices.append(QJsonObject{{"title",title},{"detail",detail},{"error",error}});});
    QObject::connect(&controller,&Controller::resumeRequired,&application,[&](const QString &,const QString &){++confirmations;controller.answerResume(scenario!="cancel");});
    QObject::connect(&controller,&Controller::completed,&application,[&]{finished=true;application.quit();});
    QTimer::singleShot(0,&application,[&]{
        if(scenario=="inspect"||scenario=="untrusted")controller.inspect(Device::fromRecord(configured));
        else if(scenario=="app"||scenario=="app-changed")controller.connectApplication(Device::fromRecord(configured),{19,"Office"});
        else controller.connectDesktop(Device::fromRecord(configured));
    });
    QTimer::singleShot(15000,&application,[&]{controller.cancel();application.exit(8);});
    const int code=application.exec();
    const auto bytes=json({{"completed",finished},{"confirmations",confirmations},{"notices",notices}})+'\n';
    if(::write(STDOUT_FILENO,bytes.constData(),static_cast<size_t>(bytes.size()))!=bytes.size())return 9;
    return code;
}
}

class ConsoleTests final : public QObject {
    Q_OBJECT
private slots:
    void strictJsonAndProtocol() {
        QVERIFY_EXCEPTION_THROWN(jsonObject("{\"state\":1,\"st\\u0061te\":2}"),Error);
        QVERIFY_EXCEPTION_THROWN(jsonObject("{\"value\":NaN}"),Error);
        QVERIFY_EXCEPTION_THROWN(jsonObject(QByteArray(512*1024+1,' ')),Error);
        auto record=capabilities();record["protocol"]="farloom-native";record["protocol_version"]=1;record["request_id"]="test";
        validateCapabilities(eventRecord(json(record),"test"));
        QVERIFY_EXCEPTION_THROWN(eventRecord(json(record),"other"),Error);
        record["remote_quit"]=true;QVERIFY_EXCEPTION_THROWN(validateCapabilities(record),Error);
    }
    void trustedIdentityAndCatalog() {
        QCOMPARE(Snapshot::fromEvent(inspected()).desktop().id,1);
        QVERIFY_EXCEPTION_THROWN(Snapshot::fromEvent(inspected(),"different-host"),Error);
        auto object=inspected();object["paired"]=false;QVERIFY_EXCEPTION_THROWN(Snapshot::fromEvent(object),Error);
        object=inspected();auto apps=object["application_catalog"].toArray();apps.append(apps[0]);object["application_catalog"]=apps;
        QVERIFY_EXCEPTION_THROWN(Snapshot::fromEvent(object),Error);
    }
    void videoRequiresMatchingDecodedEvidence() {
        const auto settings=Settings::profile("balanced");auto event=video(settings);validateVideo(event,settings,false,false);
        auto negotiated=event["negotiated"].toObject();negotiated["width"]=1280;event["negotiated"]=negotiated;
        QVERIFY_EXCEPTION_THROWN(validateVideo(event,settings,false,false),Error);
        event=video(settings,"statistics",0);QVERIFY_EXCEPTION_THROWN(validateVideo(event,settings,false,false),Error);
        validateVideo(event,settings,true,false);
        event=video(settings);event["render_fps"]=-1;QVERIFY_EXCEPTION_THROWN(validateVideo(event,settings,false,false),Error);
        event=video(settings);QVERIFY_EXCEPTION_THROWN(validateVideo(event,settings,false,true),Error);
    }
    void metricsAreOptionalAndAllowlisted() {
        auto event = video(Settings::profile("balanced"));
        QVERIFY(videoPipeline(event).isEmpty());
        auto data = pipeline();
        data["unknown"] = "unrelated";
        QJsonArray buckets;
        for (int bucket = 0; bucket < 256; ++bucket) buckets.append(bucket == 16 ? 57 : 0);
        QJsonObject intervals{{"scope","renderer_return_not_scanout_or_unique_content"},{"bucket_width_us",500},
            {"overflow_from_us",128000},{"buckets",buckets},{"overflow_samples",1},{"samples",58},
            {"max_ms",130.0},{"p95_upper_ms",8.5},{"p99_upper_ms",QJsonValue::Null},{"unknown","unrelated"}};
        data["render_return_intervals"] = intervals;
        event["pipeline"] = data;
        const auto parsed = videoPipeline(event);
        QVERIFY(!parsed.isEmpty() && !parsed.contains("unknown"));
        QCOMPARE(parsed["render_call_mean_ms"],QJsonValue(1.2));
        QCOMPARE(parsed["host_processing_mean_ms"],QJsonValue(QJsonValue::Null));
        const auto histogram = parsed["render_return_intervals"].toObject();
        QCOMPARE(histogram["buckets"].toArray(),buckets);
        QVERIFY(!histogram.contains("unknown"));
        intervals["samples"] = 59;
        data["render_return_intervals"] = intervals;
        event["pipeline"] = data;
        QVERIFY(!videoPipeline(event).contains("render_return_intervals"));
        data["rendered_frames"] = 61;
        event["pipeline"] = data;
        QVERIFY(videoPipeline(event).isEmpty());
        data = pipeline();
        data["decoded_frames"] = 61.5;
        event["pipeline"] = data;
        QVERIFY(videoPipeline(event).isEmpty());
    }
    void controllerRelaysOnlyOptInMediaDiagnostics() {
        QTemporaryDir temp;
        qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());
        qputenv("FARLOOM_TEST_SCENARIO","metrics");
        for (const bool enabled : {false,true}) {
            if (enabled) qputenv("FARLOOM_SESSION_DIAGNOSTICS","1");
            else qunsetenv("FARLOOM_SESSION_DIAGNOSTICS");
            Controller controller(QCoreApplication::applicationFilePath());
            QSignalSpy samples(&controller,&Controller::videoSample),copy(&controller,&Controller::nativeCopySummary),
                end(&controller,&Controller::completed);
            controller.connectDesktop(device());
            QTRY_COMPARE_WITH_TIMEOUT(samples.size(),1,5000);
            const auto sample = samples[0][0].value<QJsonObject>();
            QCOMPARE(sample.contains("pipeline"),enabled);
            if (enabled) QCOMPARE(sample["sample_duration_us"],QJsonValue(1000000));
            controller.cancel();
            QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,3000);
            QCOMPARE(copy.size(),enabled ? 1 : 0);
            if (enabled) {
                const auto summary = copy[0][0].value<QJsonObject>();
                QCOMPARE(summary.size(),16);
                QCOMPARE(summary["presented"],QJsonValue(60));
                QCOMPARE(summary["releases"],QJsonValue(2));
            }
        }
        qunsetenv("FARLOOM_SESSION_DIAGNOSTICS");
    }
    void settingsPreserveLegacyAndUnknownFields() {
        auto settings=Settings::profile("quality").record;settings["fps"]=75;settings["bitrate_kbps"]=28500;settings["future_preference"]="keep";
        auto parsed=Settings::fromRecord(settings);QCOMPARE(parsed.number("fps"),75);QCOMPARE(parsed.record["future_preference"],QJsonValue("keep"));
        parsed.record["width"]=3840;parsed.record["height"]=2160;QCOMPARE(parsed.number("bitrate_kbps"),28500);
        QVERIFY(parsed.arguments().contains("--no-quit-after"));QVERIFY(parsed.arguments().contains("--absolute-mouse"));
        settings["fps"]=true;QVERIFY_EXCEPTION_THROWN(Settings::fromRecord(settings),Error);
        QCOMPARE(normalizedAddress(" Desk.LOCAL. "),QString("desk.local"));
        QCOMPARE(normalizedAddress("100.64.1.2"),QString("100.64.1.2"));
        QVERIFY_EXCEPTION_THROWN(normalizedAddress("--quit"),Error);QVERIFY_EXCEPTION_THROWN(normalizedAddress("8.8.8.8"),Error);
    }
    void atomicStoreDoesNotOverwriteConcurrentOrCorruptData() {
        QTemporaryDir directory;const auto path=directory.filePath("devices.json");
        auto row=device().record;row["future"]=42;
        const QJsonObject body{{"version",1},{"devices",QJsonArray{row}},{"extra","keep"}};
        QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));file.write(json(body));file.close();
        DeviceStore store(path);const auto first=store.devices()[0];auto edited=first.settings;edited.record["width"]=1280;edited.record["height"]=720;
        store.saveSettings(first,edited);QCOMPARE(store.devices()[0].settings.number("width"),1280);
        QVERIFY(file.open(QIODevice::ReadOnly));const auto saved=jsonObject(file.readAll());file.close();QCOMPARE(saved["extra"],QJsonValue("keep"));QCOMPARE(saved["devices"].toArray()[0].toObject()["future"],QJsonValue(42));
        QCOMPARE(QFileInfo(path).permissions() & (QFile::ReadGroup|QFile::WriteGroup|QFile::ReadOther|QFile::WriteOther),QFile::Permissions{});
        QVERIFY_EXCEPTION_THROWN(store.saveSettings(first,edited),Error);
        const auto fd=::open(QFile::encodeName(path+".lock"),O_RDWR);QVERIFY(fd>=0);QVERIFY(::flock(fd,LOCK_EX|LOCK_NB)==0);
        QVERIFY_EXCEPTION_THROWN(store.saveSettings(store.devices()[0],edited),Error);::close(fd);
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate));file.write("broken");file.close();
        QVERIFY_EXCEPTION_THROWN(store.devices(),Error);QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("broken"));
    }
    void controllerRejectsUntrustedSnapshot() {
        QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","untrusted");
        Controller controller(QCoreApplication::applicationFilePath());QSignalSpy end(&controller,&Controller::completed),notices(&controller,&Controller::notice);
        QObject::connect(&controller,&Controller::busyChanged,&controller,[&](bool busy){QCOMPARE(controller.busy(),busy);});
        controller.connectDesktop(device());QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,5000);QVERIFY(!controller.busy());QVERIFY(notices.last()[2].toBool());
        QFile file(temp.filePath("trace"));QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("capabilities\ninspect\n"));
    }
    void renameAndRemoveRejectStaleRowsAndPreserveTrustMetadata() {
        QTemporaryDir directory;
        DeviceStore store(directory.filePath("devices.json"));
        auto record = device().record;
        record["native_host_uuid"] = "trusted-host";
        record["future_setting"] = 42;
        store.add(Device::fromRecord(record));
        const auto first = store.devices().first();
        store.rename(first,"新的名称");
        const auto renamed = store.devices().first();
        QCOMPARE(renamed.name,QString("新的名称"));
        QCOMPARE(renamed.record["native_host_uuid"],QJsonValue("trusted-host"));
        QCOMPARE(renamed.record["future_setting"],QJsonValue(42));
        QCOMPARE(renamed.settings.record,first.settings.record);
        QVERIFY_EXCEPTION_THROWN(store.remove(first),Error);
        QVERIFY_EXCEPTION_THROWN(store.rename(first,"过期名称"),Error);
        store.remove(renamed);
        QVERIFY(store.devices().isEmpty());
        QVERIFY_EXCEPTION_THROWN(store.remove(renamed),Error);
    }
    void newDeviceAddPreservesExistingAndRejectsDuplicate() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));store.add(device());
        auto row=device().record;row["address"]="other.local";row["native_host_uuid"]="verified-host";row["unknown"]=42;
        store.add(Device::fromRecord(row));QCOMPARE(store.devices().size(),2);
        QCOMPARE(store.devices()[1].record["unknown"],QJsonValue(42));
        QVERIFY_EXCEPTION_THROWN(store.add(device()),Error);
        QCOMPARE(store.devices().size(),2);
    }
    void pairingRequiresMatchingIdentityAndAuthenticatedInspection() {
        for(const auto &scenario:{"pair-ok","pair-changed"}){
            QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO",scenario);
            Controller controller(QCoreApplication::applicationFilePath());QSignalSpy pins(&controller,&Controller::pairingPin),done(&controller,&Controller::completed),paired(&controller,&Controller::pairingComplete);
            controller.pair(device());QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
            QCOMPARE(pins.size(),1);QCOMPARE(paired.size(),QByteArray(scenario)=="pair-ok"?1:0);
            QFile trace(temp.filePath("trace"));QVERIFY(trace.open(QIODevice::ReadOnly));
            QCOMPARE(trace.readAll(),QByteArray(scenario)=="pair-ok"?QByteArray("capabilities\npair-host\ninspect\n"):QByteArray("capabilities\npair-host\n"));
        }
    }
    void resumeConfirmationAndChangedStateNeverLaunch() {
        for(const auto &scenario:{"busy-cancel","busy-changed"}) {
            QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO",scenario);
            Controller controller(QCoreApplication::applicationFilePath());QSignalSpy confirm(&controller,&Controller::resumeRequired),end(&controller,&Controller::completed);
            controller.connectDesktop(device());QTRY_COMPARE_WITH_TIMEOUT(confirm.size(),1,5000);QVERIFY(controller.awaitingResume());
            controller.answerResume(QByteArray(scenario)=="busy-changed");QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,5000);
            QFile file(temp.filePath("trace"));QVERIFY(file.open(QIODevice::ReadOnly));const auto trace=file.readAll();QVERIFY(!trace.contains("resume\n"));QVERIFY(!trace.contains("start\n"));
        }
    }
    void liveMetricsExpireOnceWithoutEndingSession() {
        QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","stream");
        Controller controller(QCoreApplication::applicationFilePath());QSignalSpy notices(&controller,&Controller::notice),end(&controller,&Controller::completed);
        controller.connectDesktop(device());
        QTRY_VERIFY_WITH_TIMEOUT(!notices.isEmpty() && notices.last()[0].toString()=="正在串流",5000);
        QTRY_COMPARE_WITH_TIMEOUT(notices.last()[0].toString(),QString("画面统计暂未更新"),5000);
        const auto count=notices.size();QTest::qWait(200);QCOMPARE(notices.size(),count);QVERIFY(controller.busy());
        controller.cancel();QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,5000);QVERIFY(!controller.busy());
    }
    void cancelledLeaderCannotLeaveStubbornChild() {
        QTemporaryDir temp;const auto trace=temp.filePath("trace");qputenv("FARLOOM_TEST_TRACE",trace.toUtf8());qputenv("FARLOOM_TEST_SCENARIO","stubborn-child");
        Controller controller(QCoreApplication::applicationFilePath());QSignalSpy end(&controller,&Controller::completed);
        controller.inspect(device());QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(trace+".child"),5000);
        QFile file(trace+".child");QVERIFY(file.open(QIODevice::ReadOnly));const auto child=file.readAll().toInt();QVERIFY(child>0);
        controller.cancel();QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,4000);
        auto dead=[child]{QFile stat(QString("/proc/%1/stat").arg(child));if(!stat.open(QIODevice::ReadOnly))return true;const auto data=stat.readAll();return data.mid(data.lastIndexOf(')')+2,1)=="Z";};
        QTRY_VERIFY_WITH_TIMEOUT(dead(),2000);
    }
    void displaysBindResponsesAndCloseWithoutDisconnecting() {
        QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","stream");
        Controller controller(QCoreApplication::applicationFilePath());QSignalSpy rendered(&controller,&Controller::renderedChanged),picker(&controller,&Controller::displayPickerRequested),result(&controller,&Controller::displayResult),end(&controller,&Controller::completed);
        controller.connectDesktop(device());QTRY_VERIFY_WITH_TIMEOUT(!rendered.isEmpty()&&rendered.last()[0].toBool(),5000);
        controller.displays("open_displays");QTRY_COMPARE_WITH_TIMEOUT(picker.size(),1,1000);
        controller.displays("read_displays");QTRY_COMPARE_WITH_TIMEOUT(result.size(),1,1000);
        controller.displays("switch_display","DP-2");QTRY_COMPARE_WITH_TIMEOUT(result.size(),2,1000);
        const auto screens=qvariant_cast<QJsonArray>(result.last()[0]);QVERIFY(screens[1].toObject()["current"].toBool());
        controller.displays("close_displays");QTest::qWait(100);QVERIFY(controller.busy());QCOMPARE(end.size(),0);
        controller.cancel();QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,2000);
    }
    void diagnosticsKeepValidatedMilestonesAndOneOutcomePerAttempt() {
        using Stage = Controller::Stage;
        using Outcome = Controller::Outcome;
        Controller controller(QCoreApplication::applicationFilePath());
        QSignalSpy diagnostics(&controller,&Controller::connectionDiagnostic), end(&controller,&Controller::completed);
        const QList<Stage> launch{Stage::CheckingClient,Stage::CheckingHost,Stage::VerifyingSession,Stage::SessionVerified,
            Stage::Launching,Stage::RtspHandshake};
        auto expect=[&](QList<Stage> stages, Outcome outcome) {
            QCOMPARE(diagnostics.size(),stages.size()+1);
            for (qsizetype index=0;index<stages.size();++index) {
                QCOMPARE(diagnostics[index][0].value<Stage>(),stages[index]);
                QCOMPARE(diagnostics[index][1].value<Outcome>(),Outcome::Progress);
            }
            QCOMPARE(diagnostics.last()[0].value<Stage>(),stages.last());
            QCOMPARE(diagnostics.last()[1].value<Outcome>(),outcome);
            diagnostics.clear();
        };
        const auto beforePicture=launch + QList<Stage>{Stage::Connected,Stage::VideoReady};
        qputenv("FARLOOM_TEST_SCENARIO","diagnostic-rtsp");
        const auto cancelDuringError=connect(&controller,&Controller::notice,&controller,[&](const QString &,const QString &,bool failed) {
            if (failed) controller.cancel();
        });
        controller.connectDesktop(device());
        QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,5000);
        disconnect(cancelDuringError);
        expect(launch,Outcome::NativeFailed);

        qputenv("FARLOOM_TEST_SCENARIO","diagnostic-unknown");
        controller.connectDesktop(device());
        QTRY_COMPARE_WITH_TIMEOUT(end.size(),2,5000);
        expect(launch + QList<Stage>{Stage::Other},Outcome::NativeFailed);

        qputenv("FARLOOM_TEST_SCENARIO","diagnostic-bad-size");
        controller.connectDesktop(device());
        QTRY_COMPARE_WITH_TIMEOUT(end.size(),3,5000);
        expect(beforePicture,Outcome::InvalidEvidence);

        qputenv("FARLOOM_TEST_SCENARIO","diagnostic-wait");
        controller.connectDesktop(device());
        QTRY_COMPARE_WITH_TIMEOUT(diagnostics.size(),beforePicture.size(),5000);
        controller.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(end.size(),4,5000);
        expect(beforePicture,Outcome::Cancelled);

        qputenv("FARLOOM_TEST_SCENARIO","diagnostic-render");
        controller.connectDesktop(device());
        QTRY_COMPARE_WITH_TIMEOUT(diagnostics.size(),beforePicture.size()+1,5000);
        QVERIFY(!controller.firstRenderSample().isEmpty());
        controller.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(end.size(),5,5000);
        expect(beforePicture + QList<Stage>{Stage::FirstRender},Outcome::Disconnected);
    }
    void closedPickerCannotPublishLateInventory() {
        QTemporaryDir temp;qputenv("FARLOOM_TEST_TRACE",temp.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","late-display");
        Controller controller(QCoreApplication::applicationFilePath());QSignalSpy rendered(&controller,&Controller::renderedChanged),picker(&controller,&Controller::displayPickerRequested),result(&controller,&Controller::displayResult),end(&controller,&Controller::completed);
        controller.connectDesktop(device());QTRY_VERIFY_WITH_TIMEOUT(!rendered.isEmpty()&&rendered.last()[0].toBool(),5000);
        controller.displays("open_displays");QTRY_COMPARE_WITH_TIMEOUT(picker.size(),1,1000);
        controller.displays("read_displays");QTest::qWait(30);controller.displays("close_displays");
        QTest::qWait(200);QCOMPARE(result.size(),0);QVERIFY(controller.busy());
        controller.cancel();QTRY_COMPARE_WITH_TIMEOUT(end.size(),1,2000);
    }
};

int main(int argc,char **argv) {
    if(argc>1 && QByteArray(argv[1])=="--native-child")return superviseNative(argc-2,argv+2);
    QCoreApplication application(argc,argv);
    if(argc>1 && QByteArray(argv[1])=="--real-controller")return realController(application);
    if(argc>1 && QStringList{"capabilities","inspect","start","resume","pair-host"}.contains(QString::fromLocal8Bit(argv[1])))return fixture(application);
    ConsoleTests tests;return QTest::qExec(&tests,argc,argv);
}
#include "tests.moc"
