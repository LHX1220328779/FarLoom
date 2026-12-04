#include "controller.h"
#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSet>
#include <QRegularExpression>
#include <climits>
#include <signal.h>
#include <unistd.h>

namespace FarLoom {
namespace {
void check(bool valid, const char *message) { if (!valid) throw Error(QString::fromUtf8(message)); }
bool tuningCommand(const QString &command) {
    static const QStringList commands{"read_tuning","set_rate","host_audio_on","host_audio_off","local_audio_on","local_audio_off",
                                      "auto_rate_on","auto_rate_off"};
    return commands.contains(command);
}
Controller::Stage nativeStage(const QJsonValue &value) {
    using Stage = Controller::Stage;
    static const QHash<QString, Stage> stages{
        {"platform initialization",Stage::PlatformInitialization}, {"name resolution",Stage::NameResolution},
        {"audio stream initialization",Stage::AudioInitialization}, {"RTSP handshake",Stage::RtspHandshake},
        {"control stream initialization",Stage::ControlInitialization}, {"video stream initialization",Stage::VideoInitialization},
        {"input stream initialization",Stage::InputInitialization}, {"control stream establishment",Stage::ControlEstablishment},
        {"video stream establishment",Stage::VideoEstablishment}, {"audio stream establishment",Stage::AudioEstablishment},
        {"input stream establishment",Stage::InputEstablishment}};
    return stages.value(value.toString(), Stage::Other);
}
QJsonObject copySummary(const QByteArray &line) {
    static const QByteArray prefix("INFO: FARLOOM_CUDA_SDL summary ");
    static const QList<QByteArray> names{"cuda_frames","copied","presented","fallback_frames","registrations","releases","failures","clean",
        "cpu_frames","cpu_presented","requested","mode","width","height","cpu_nv12_presented","fallback_presented"};
    if (!line.startsWith(prefix)) return {};
    const auto fields = line.mid(prefix.size()).split(' ');
    if (fields.size() != names.size()) return {};
    QJsonObject result;
    for (qsizetype index = 0; index < names.size(); ++index) {
        const auto &name = names[index];
        const auto &field = fields[index];
        if (!field.startsWith(name + '=')) return {};
        const auto value = field.mid(name.size() + 1);
        bool ok = false;
        const auto number = value.toUInt(&ok);
        const uint maximum = name == "width" || name == "height" ? 8192 :
            name == "clean" || name == "mode" || name == "requested" ? 1 : UINT_MAX;
        if (!ok || number > maximum || QByteArray::number(number) != value) return {};
        result[QString::fromLatin1(name)] = double(number);
    }
    return result;
}
}
Controller::Controller(QString client, QObject *parent) : QObject(parent), m_client(std::move(client)),
    m_diagnostics(qEnvironmentVariable("FARLOOM_SESSION_DIAGNOSTICS") == "1") {
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    m_process.setWorkingDirectory("/");
    m_deadline.setSingleShot(true); m_kill.setSingleShot(true); m_metricsExpiry.setSingleShot(true);
    m_clipboardTimeout.setSingleShot(true);
    connect(&m_clipboardTimeout, &QTimer::timeout, this, [this] {
        m_clipboardControl.clear();
        emit clipboardResult(409);
    });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &Controller::receive);
    connect(&m_process, &QProcess::readyReadStandardError, this, &Controller::receiveDiagnostics);
    connect(&m_process, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, &Controller::finish);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) { fail("无法启动原生组件：" + m_process.errorString(), Outcome::ProcessStartFailed); idle(); }
    });
    connect(&m_deadline, &QTimer::timeout, this, [this] { fail("原生组件响应超时，请检查电脑和网络后重试。", Outcome::Timeout); });
    connect(&m_kill, &QTimer::timeout, this, [this] {
        const auto pid=m_process.processId();
        if (m_process.state() != QProcess::NotRunning && pid>1) ::kill(static_cast<pid_t>(pid),SIGUSR1);
    });
    connect(&m_metricsExpiry, &QTimer::timeout, this, [this] {
        if (m_liveMetrics && m_rendered && !m_stopping) emit videoSample({});
        if (m_step == Step::Session && !m_stopping) emit notice("画面统计暂未更新", "连接仍保留；收到新的原生样本后恢复显示。", false);
    });
}
Controller::~Controller() {
    if (m_process.state() != QProcess::NotRunning) {
        const auto pid=m_process.processId();
        if(pid>1)::kill(static_cast<pid_t>(pid),SIGUSR1);
        else m_process.terminate();
        m_process.waitForFinished(1500);
    }
}
void Controller::inspect(const Device &device) { begin(device, false); }
void Controller::connectDesktop(const Device &device) { begin(device, true); }
void Controller::connectApplication(const Device &device,const App &app) {
    begin(device,true,app);
}
void Controller::resumeApplication(const Device &device,const App &app) {
    begin(device,true,app,true);
}
void Controller::pair(const Device &device) {
    if(busy())return;
    begin(device,false);m_pairing=true;
}
void Controller::begin(const Device &device, bool connectDesktop, const App &app, bool resumeOnly) {
    if (busy()) return;
    m_device = device; m_connect = connectDesktop; m_resume = false; m_confirmedResume = false;
    m_pairing=m_paired=m_hasPairing=false;m_pairUuid.clear();m_selected=app;m_resumeOnly=resumeOnly;
    m_stopping = false; m_error.clear(); m_controls.clear(); m_controlEpochs.clear();m_pickerOpen=false;++m_displayEpoch;
    m_clipboardTimeout.stop(); m_clipboardControl.clear();
    m_rendered = m_inspected = m_disconnected = m_cancelledEvent = false;
    m_sessionConnected = false;
    m_disconnectAcknowledged = m_localDisconnectConfirmed = false;
    m_firstRender = {};
    m_outcome = Outcome::Progress; m_reportedStages.clear();
    m_capabilities = false;
    m_step = Step::Capabilities;
    emit busyChanged(true);
    emit notice("正在核实组件", "正在读取原生连接能力。", false);
    start(Step::Capabilities, {"capabilities"}, 8000);
}
void Controller::start(Step step, QStringList arguments, int timeout) {
    check(m_process.state() == QProcess::NotRunning, "上一原生操作尚未结束");
    m_step = step; m_pending.clear(); m_stderr.clear(); m_discardStderr = false; m_records = 0;
    if (step == Step::Capabilities) reportStage(Stage::CheckingClient);
    else if (step == Step::Inspect) reportStage(m_confirmedResume ? Stage::RecheckingHost : Stage::CheckingHost);
    else if (step == Step::Session) reportStage(Stage::VerifyingSession);
    m_token = requestId(); arguments << "--request-id" << m_token;
    if (!QFileInfo(m_client).isAbsolute() || !QFileInfo(m_client).isExecutable()) {
        fail("原生组件路径必须是可执行文件的绝对路径。", Outcome::ProcessStartFailed); idle(); return;
    }
    if (timeout) m_deadline.start(timeout); else m_deadline.stop();
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove("FARLOOM_AUTO_BITRATE_FLOOR_KBPS");
    if (!m_config.isEmpty())
        environment.insert("XDG_CONFIG_HOME", m_config);
#if defined(STUDIO_WORKBENCH_GUARDED_VIEWER) || defined(STUDIO_SESSION_FIXTURE)
    if (step == Step::Session)
        environment.insert("FARLOOM_AUTO_BITRATE_FLOOR_KBPS", QString::number(m_device.settings.autoBitrateFloorKbps()));
#endif
    m_process.setProcessEnvironment(environment);
    m_process.start(QCoreApplication::applicationFilePath(), QStringList{"--native-child",m_client}+arguments, QIODevice::ReadWrite);
}
void Controller::inspectCurrent() {
    m_inspectingUuid.clear();
    QStringList arguments{"inspect", m_device.address};
    const auto expected = m_confirmedResume ? m_confirmed.uuid : m_identities.value(m_device.address,m_device.record["native_host_uuid"].toString());
    if (!expected.isEmpty()) arguments << "--host-uuid" << expected;
    emit notice("正在核实主机", "核对配对身份、当前会话和桌面应用。", false);
    start(Step::Inspect, arguments, 65000);
}
void Controller::startSession() {
    m_inspected = m_rendered = m_disconnected = m_cancelledEvent = false;
    QStringList args{m_resume ? "resume" : "start", m_device.address, "--host-uuid", m_snapshot.uuid,
        "--app-id", QString::number(m_app.id), "--app-name=" + m_app.name};
    args += m_device.settings.arguments(); args << "--control-stdin";
    if (m_resume) args << "--resume-only";
    emit notice(m_resume ? "正在继续会话" : "正在连接", m_device.settings.summary(), false);
    start(Step::Session, args, 90000);
}
void Controller::answerResume(bool accepted) {
    if (!awaitingResume()) return;
    if (!accepted) { emit notice("已取消连接", "远端会话保持原样。", false); idle(Outcome::Cancelled); return; }
    m_confirmed = m_snapshot; m_confirmedResume = true; m_resume = true;
    inspectCurrent();
}
void Controller::control(const QString &command, const QString &target) {
    check(m_controls.size() < 8, "本地控制请求过多");
    const auto id = requestId();
    QJsonObject request{{"request_id",m_token},{"control_id",id},{"command",command}};
    if (command == "switch_display") request["display_id"] = text(target,512);
    if (command == "set_rate") request["percent"] = target;
    const auto bytes = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    check(m_process.write(bytes) == bytes.size(), "本地断开请求写入失败");
    if (command == "clipboard_paste") {
        m_clipboardControl = id;
        m_clipboardTimeout.start(4000);
        return;
    }
    m_controls.insert(id,{command,target});
    m_controlEpochs.insert(id,m_displayEpoch);
}
bool Controller::pasteClipboard() {
    if (m_step != Step::Session || !m_rendered || m_stopping || !m_clipboardControl.isEmpty()) return false;
    try {
        control("clipboard_paste");
        return true;
    } catch (const Error &) { return false; }
}
void Controller::displays(const QString &command, const QString &target) {
    if (m_step != Step::Session || !m_rendered || m_stopping) return;
    if (!QStringList{"open_displays","close_displays","read_displays","switch_display"}.contains(command)) return;
    if(command=="close_displays"){m_pickerOpen=false;++m_displayEpoch;}
    try { control(command,target); }
    catch (const Error &error) { emit notice("显示器操作未完成",QString::fromUtf8(error.what()),true); }
}
bool Controller::tune(const QString &command, const QString &target) {
    if (m_step != Step::Session || !m_rendered || m_stopping || !tuningCommand(command)) return false;
    try { control(command, target); return true; } catch (const Error &) { return false; }
}
void Controller::cancel() {
    if (!busy() || m_stopping) return;
    if (m_step == Step::Confirm) { answerResume(false); return; }
    m_stopping = true; m_deadline.stop(); m_metricsExpiry.stop();
    emit notice("正在结束本地连接", "保留远端应用。", false);
    if (m_step == Step::Session || m_step == Step::Pair) {
        try { control(m_rendered ? "disconnect" : "cancel"); }
        catch (const Error &) { m_process.terminate(); }
        m_kill.start(4500);
    } else { m_process.terminate(); m_kill.start(1000); }
}
void Controller::receive() {
    m_pending += m_process.readAllStandardOutput();
    if (!m_error.isEmpty()) { m_pending.clear(); return; }
    try {
        for (;;) {
            const auto newline = m_pending.indexOf('\n');
            if (newline < 0) break;
            auto line = m_pending.left(newline); m_pending.remove(0,newline + 1);
            if (line.endsWith('\r')) line.chop(1);
            check(!line.isEmpty(), "原生组件返回空状态");
            if (m_step != Step::Session) check(++m_records <= 64, "原生组件返回过多状态");
            consume(eventRecord(line,m_token));
        }
        check(m_pending.size() <= 512 * 1024, "原生状态记录过大");
    } catch (const std::exception &error) { fail(QString::fromUtf8(error.what())); }
}
void Controller::receiveDiagnostics() {
    const auto bytes = m_process.readAllStandardError();
    if (!m_diagnostics || m_step != Step::Session) return;
    for (qsizetype offset = 0; offset < bytes.size();) {
        const auto newline = bytes.indexOf('\n', offset);
        const auto length = (newline < 0 ? bytes.size() : newline) - offset;
        if (m_stderr.size() + length > 1024) m_discardStderr = true;
        if (!m_discardStderr) m_stderr.append(bytes.constData() + offset, length);
        if (newline < 0) break;
        if (!m_discardStderr) {
            if (m_stderr.endsWith('\r')) m_stderr.chop(1);
            const auto summary = copySummary(m_stderr);
            if (!summary.isEmpty()) emit nativeCopySummary(summary);
        }
        m_stderr.clear();
        m_discardStderr = false;
        offset = newline + 1;
    }
}
void Controller::consume(const QJsonObject &event) {
    const auto state = event["state"].toString();
    if (state == "failed") {
        const auto message = text(event["error"]);
        if (m_step == Step::Session && m_inspected && event.contains("stage") &&
            event["host_uuid"].isString() && event["host_uuid"].toString().compare(m_snapshot.uuid, Qt::CaseInsensitive) == 0 &&
            event["app_id"] == m_app.id) reportStage(nativeStage(event["stage"]));
        fail(message, Outcome::NativeFailed);
        return;
    }
    if (m_step == Step::Capabilities) {
        check(m_records == 1, "原生能力记录重复"); validateCapabilities(event); m_capabilities = true;m_hasPairing=event["pair_host"].isBool()&&event["pair_host"].toBool(); return;
    }
    if(m_step==Step::Pair){
        if(state=="pairing_pin"){
            check(m_records==1 && event["host_verified"].isBool() && !event["host_verified"].toBool(),"配对流程状态异常");
            m_pairUuid=text(event["host_uuid"],128,true);const auto pin=text(event["pin"],4);
            check(QRegularExpression("^[0-9]{4}$").match(pin).hasMatch(),"配对码格式无效");
            if(!m_stopping)emit pairingPin(pin);
            return;
        }
        if(state=="disconnect_requested" || state=="cancelled")return;
        check(state=="paired" && m_records==2 && text(event["host_uuid"],128,true)==m_pairUuid &&
            event["paired"].isBool() && event["paired"].toBool() && event["tls_pin_verified"].isBool() && event["tls_pin_verified"].toBool(),"未收到经过验证的配对结果");
        check(QRegularExpression("^[a-f0-9]{64}$").match(text(event["server_certificate_sha256"],64)).hasMatch(),"配对证书摘要无效");
        m_paired=true;return;
    }
    if (m_step == Step::Inspect) {
        if (state == "inspecting") {
            check(m_records == 1, "主机检查顺序异常"); m_inspectingUuid = text(event["host_uuid"],128,true);
            const auto expected = m_confirmedResume ? m_confirmed.uuid : m_identities.value(m_device.address,m_device.record["native_host_uuid"].toString());
            check(expected.isEmpty() || m_inspectingUuid.compare(expected,Qt::CaseInsensitive) == 0, "主机身份改变，未继续连接");
        } else {
            check(state == "inspected" && m_records == 2 && !m_inspectingUuid.isEmpty(), "主机认证记录不完整");
            m_snapshot = Snapshot::fromEvent(event,m_inspectingUuid);
        }
        return;
    }
    check(m_step == Step::Session, "当前没有对应的原生会话");
    if (event.contains("host_uuid")) check(text(event["host_uuid"],128,true).compare(m_snapshot.uuid,Qt::CaseInsensitive) == 0, "会话主机身份不符");
    if (event.contains("app_id")) check(integer(event["app_id"],INT_MIN,INT_MAX) == m_app.id, "会话应用身份不符");
    if (event.contains("remote_app_quit_requested")) check(event["remote_app_quit_requested"].isBool() && !event["remote_app_quit_requested"].toBool(), "远端应用结束语义不符");
    if (state == "inspecting") { text(event["host_uuid"],128,true); return; }
    if (state == "inspected") {
        const auto live = Snapshot::fromEvent(event,m_snapshot.uuid);
        check(live.contains(m_app) && live.current == (m_resume ? m_app.id : 0), "应用或会话已经改变，未继续连接");
        m_inspected = true; reportStage(Stage::SessionVerified); return;
    }
    if (state == "cancelled") {
        check(m_stopping, "收到未请求的取消状态");
        m_cancelledEvent = m_inspected && event.contains("host_uuid") && event.contains("app_id") &&
            event["remote_app_quit_requested"].isBool();
        return;
    }
    if (state == "clipboard_result") {
        check(m_inspected && m_rendered && event.contains("host_uuid") && event.contains("app_id"),
              "剪贴板响应不属于已认证的会话");
        const auto id = text(event["control_id"],128,true);
        const auto status = integer(event["status"],100,599);
        check(status == 200 || status == 404 || status == 409 || status == 422, "剪贴板响应无效");
        if (!m_stopping && id == m_clipboardControl) {
            m_clipboardTimeout.stop();
            m_clipboardControl.clear();
            emit clipboardResult(status);
        }
        return;
    }
    if (state == "disconnect_requested" || state == "control_rejected" || state == "display_result" || state == "tuning_result") {
        const auto id = text(event["control_id"],128,true);
        check(m_controls.contains(id), "控制响应不属于本次请求");
        const auto pending = m_controls.take(id);
        const auto epoch=m_controlEpochs.take(id);
        check(state != "control_rejected", "原生组件拒绝本地断开请求");
        if (state == "tuning_result") {
            check(m_rendered && event.contains("host_uuid") && event.contains("app_id") && event["values"].isObject() &&
                  tuningCommand(pending.first), "会话设置响应不匹配");
            const auto values = event["values"].toObject();
            const int status = integer(event["status"],100,599);
            if (status == 200 && pending.first == "set_rate")
                check(values["percent"].toInt(-1) == pending.second.toInt(), "主机未确认码率");
            if (status == 200 && (pending.first == "auto_rate_on" || pending.first == "auto_rate_off")) {
                check(values["autoBitrate"].isBool() && values["autoBitrate"].toBool() == (pending.first == "auto_rate_on"), "原生组件未确认自动码率模式");
                integer(values["percent"],1,100);
                integer(values["encoderKbps"],1,m_device.settings.number("bitrate_kbps"));
            }
            if (status == 408 && pending.first == "auto_rate_off" && values.contains("autoBitrate"))
                check(values["autoBitrate"] == false &&
                    (values.size() == 1 || (values.size() == 2 && values["hostAudio"].isBool())),
                    "原生组件未确认关闭自动码率");
            if (!m_stopping) emit tuningResult(pending.first, values, status);
            return;
        }
        if (state == "display_result") {
            check(m_rendered && event.contains("host_uuid") && event.contains("app_id") &&
                QStringList{"open_displays","close_displays","read_displays","switch_display"}.contains(pending.first), "显示器响应不属于当前会话");
            const int status = integer(event["status"],100,599);
            check(event["displays"].isArray() && event["displays"].toArray().size() <= 12,"显示器列表无效");
            const auto displays = event["displays"].toArray(); QSet<QString> ids; QSet<int> indices; QString current;
            for (const auto &entry : displays) {
                check(entry.isObject(),"显示器条目无效"); const auto output=entry.toObject();
                const auto identity=text(output["id"],512); text(output["name"],512); const int slot=integer(output["index"],0,11);
                integer(output["width"],1,32768); integer(output["height"],1,32768);
                check(output["current"].isBool() && !ids.contains(identity) && !indices.contains(slot),"显示器身份重复或无效");
                ids.insert(identity);indices.insert(slot);
                if (output["current"].toBool()) {check(current.isEmpty(),"当前显示器不唯一");current=identity;}
            }
            if (status==200 && (pending.first=="read_displays" || pending.first=="switch_display"))
                check(!current.isEmpty() && (pending.second.isEmpty() || current==pending.second),"主机未确认当前显示器");
            if ((m_pickerOpen || qEnvironmentVariableIsSet("FARLOOM_VIEWPORT")) && epoch==m_displayEpoch && (pending.first == "read_displays" || pending.first == "switch_display" || status != 200)) emit displayResult(displays,status);
            return;
        }
        check(pending.first=="cancel" || pending.first=="disconnect","原生控制动作不匹配");
        check(event["remote_app_quit_requested"].isBool() && !event["remote_app_quit_requested"].toBool(), "原生断开未确认保留远端应用");
        if (state == "disconnect_requested" && pending.first == "disconnect") m_disconnectAcknowledged = true;
        return;
    }
    check(m_inspected && event.contains("host_uuid") && event.contains("app_id"), "会话状态缺少已认证主机和应用");
    if (state == "tuning_update") {
        check(m_rendered && !event.contains("control_id") && event["values"].isObject(), "自动码率状态不属于当前会话");
        const int status = integer(event["status"],100,599);
        auto values = event["values"].toObject();
        if (status == 200) {
            check(values["autoBitrate"] == true, "自动码率确认状态无效");
            integer(values["percent"],1,100);
            integer(values["encoderKbps"],1,m_device.settings.number("bitrate_kbps"));
        }
        if (values.contains("autoBitrateReason")) {
            const auto reason = values.value("autoBitrateReason").toString();
            if (!m_diagnostics || status != 200 ||
                (reason != "network" && reason != "frame_rate" && reason != "frame_rate_restore" &&
                 reason != "recovery" && reason != "floor"))
                values.remove("autoBitrateReason");
        }
        if (!m_stopping) emit tuningUpdated(values,status);
        return;
    }
    if (state == "disconnected") {
        check(event["remote_app_quit_requested"].isBool() && !event["remote_app_quit_requested"].toBool(), "断开未确认保留远端应用");
        m_disconnected = true; m_metricsExpiry.stop(); return;
    }
    if (state == "connecting") {
        if (event.contains("operation")) check(event["operation"] == (m_resume ? "resume" : "start"), "原生连接动作不匹配");
        if (event.contains("stage")) reportStage(nativeStage(event["stage"]));
        else if (event.contains("operation")) reportStage(Stage::Launching);
        return;
    }
    if (state == "connected") { m_sessionConnected = true; reportStage(Stage::Connected); return; }
    if (state == "viewer_picture") {
        check(event["width"] == m_device.settings.record["width"] && event["height"] == m_device.settings.record["height"],
              "远程画面尺寸与请求不符");
        if (!m_stopping) emit viewerPicture();
        return;
    }
    if (state == "viewer_tabs" || state == "viewer_fullscreen") {
        if (m_rendered && !m_stopping) emit viewerCommand(state);
        return;
    }
    if (state == "display_picker") {
        check(m_rendered,"首帧前不能选择显示器");m_pickerOpen=true;++m_displayEpoch;emit displayPickerRequested();return;
    }
    check(QStringList{"video_ready","streaming","resumed","statistics"}.contains(state), "不支持的原生会话状态");
    validateVideo(event,m_device.settings,m_rendered,m_resume);
    if (state == "video_ready") {
        reportStage(Stage::VideoReady);
        emit notice("等待首帧", "媒体已就绪，等待实际渲染。",false); return;
    }
    if (m_liveMetrics && !m_stopping) {
        const auto video = event["negotiated"].toObject();
        QJsonObject sample{{"width",video["width"]},{"height",video["height"]},{"codec",video["codec"]},
            {"hardware",video["hardware_decoder"]},{"fps",event["render_fps"]},{"received",event["received_fps"]},{"loss",event["network_drop_pct"]}};
        if (m_diagnostics) {
            const auto pipeline = videoPipeline(event);
            if (!pipeline.isEmpty()) {
                sample["sample_duration_us"] = event["sample_duration_us"];
                sample["pipeline"] = pipeline;
            }
        }
        emit videoSample(sample);
    }
    if (!m_rendered) {
        m_firstRender = {{"state",state},{"rendered_frames",event["rendered_frames"]},{"sample_duration_us",event["sample_duration_us"]}};
        m_rendered = true; reportStage(Stage::FirstRender); emit renderedChanged(true);
    }
    m_deadline.stop();
    if (!m_stopping) {
        if (m_liveMetrics) {
            const auto video = event["negotiated"].toObject();
            emit notice("正在串流", QString("%1 × %2 · %3 · %4\n接收 %5 fps · 渲染 %6 fps · 网络丢帧 %7%")
                .arg(video["width"].toInt()).arg(video["height"].toInt()).arg(video["codec"].toString().toUpper())
                .arg(video["hardware_decoder"].toBool() ? "硬件解码" : "软件解码")
                .arg(event["received_fps"].toDouble(),0,'f',1).arg(event["render_fps"].toDouble(),0,'f',1)
                .arg(event["network_drop_pct"].toDouble(),0,'f',2),false);
        } else if (!m_metricsExpiry.isActive()) {
            emit notice("正在串流", {}, false);
        }
        m_metricsExpiry.start(3500);
    }
}
void Controller::finish(int code, QProcess::ExitStatus exitStatus) {
    m_deadline.stop(); m_kill.stop(); receive(); receiveDiagnostics();
    if (!m_pending.isEmpty() && m_error.isEmpty()) m_error = "原生组件状态记录被截断";
    if (!m_error.isEmpty()) { emit notice("操作未完成",m_error,true); idle(); return; }
    if (m_stopping) {
        m_localDisconnectConfirmed = m_disconnectAcknowledged && exitStatus == QProcess::NormalExit &&
            ((code == 4 && m_cancelledEvent) || (code == 0 && m_disconnected));
        emit notice("本地操作已结束", "没有请求结束远端应用。",false); idle(Outcome::Cancelled); return;
    }
    if (exitStatus != QProcess::NormalExit || code != 0) {
        qWarning().noquote() << "FarLoom native exit:" << code << "step:" << int(m_step);
        if (m_step == Step::Session && m_inspected && !m_rendered && !m_disconnected && !m_cancelledEvent)
            emit verifiedSessionExitedBeforeRender();
        emit notice("原生组件未完成",QString("退出码 %1，请检查电脑与网络后重试。").arg(code),true); idle(Outcome::ProcessExited); return;
    }
    try {
        if (m_step == Step::Capabilities) {
            check(m_capabilities && m_records == 1,"未收到完整原生能力");
            if(m_pairing){check(m_hasPairing,"当前原生组件不支持首次配对，请使用新的开发组件");start(Step::Pair,{"pair-host",m_device.address,"--control-stdin"},90000);}
            else inspectCurrent();
            return;
        }
        if(m_step==Step::Pair){
            check(m_paired,"配对未完成");m_identities[m_device.address]=m_pairUuid;inspectCurrent();return;
        }
        if (m_step == Step::Inspect) {
            check(m_records == 2 && !m_snapshot.uuid.isEmpty(),"主机认证未完成");
            m_identities[m_device.address] = m_snapshot.uuid;
            emit hostInspected(m_device.address,m_snapshot);
            if (!m_connect) {
                if(m_pairing)emit pairingComplete(m_device.address,m_snapshot.uuid);
                emit notice(m_snapshot.current ? "主机正在使用" : "主机可连接", m_snapshot.current ? m_snapshot.active().name : "配对身份已核实。",false); idle(); return;
            }
            if (m_confirmedResume) {
                check(m_snapshot.current == m_confirmed.current && m_snapshot.contains(m_app),"确认后主机会话已改变，请重新检查");
                startSession(); return;
            }
            m_app = m_selected.id ? m_selected : m_snapshot.desktop();
            check(m_snapshot.contains(m_app),"所选应用已改变，请刷新目录后重试");
            if (m_resumeOnly)
                check(m_selected.id && m_snapshot.current == m_selected.id, "原远程应用已改变或退出，未启动新的应用");
            if (m_snapshot.current) {
                check(m_snapshot.current == m_app.id,"主机正在运行其他应用，未接管或结束它");
                m_step = Step::Confirm; reportStage(Stage::AwaitingResume); emit notice("主机正在使用", "请确认是否继续同一桌面会话。",false);
                emit resumeRequired(m_snapshot.name,m_app.name); return;
            }
            startSession(); return;
        }
        check(m_step == Step::Session && m_rendered && m_disconnected,"未收到完整渲染与断开证据");
        emit notice("本地连接已断开","远端应用保持运行。",false); idle(Outcome::Disconnected);
    } catch (const std::exception &error) { fail(QString::fromUtf8(error.what())); idle(); }
}
void Controller::reportStage(Stage stage) {
    if (!m_connect || m_stopping || m_outcome != Outcome::Progress || m_reportedStages.contains(stage) ||
        (!m_reportedStages.isEmpty() && m_stage == Stage::FirstRender)) return;
    m_stage = stage;
    m_reportedStages.insert(stage);
    emit connectionDiagnostic(stage, Outcome::Progress);
}
void Controller::fail(const QString &message, Outcome outcome) {
    qWarning().noquote() << "FarLoom control failure:" << message;
    if (m_error.isEmpty()) {
        m_error = message;
        if (!m_stopping) m_outcome = outcome;
    }
    m_deadline.stop(); m_metricsExpiry.stop();
    emit notice("操作未完成",m_error,true);
    if (m_process.state() != QProcess::NotRunning) { m_process.terminate(); m_kill.start(1000); }
}
void Controller::idle(Outcome outcome) {
    m_deadline.stop(); m_kill.stop(); m_metricsExpiry.stop();
    m_clipboardTimeout.stop(); m_clipboardControl.clear();
    if (m_connect) {
        if (m_outcome != Outcome::Progress) outcome = m_outcome;
        else if (m_stopping) outcome = m_rendered && m_disconnected ? Outcome::Disconnected : Outcome::Cancelled;
        emit connectionDiagnostic(m_stage, outcome);
    }
    m_step = Step::Idle; emit busyChanged(false); emit completed();
    emit renderedChanged(false);
}
}
