#include "studiosession.h"
#include "sessionnative.h"
#include <algorithm>

using namespace FarLoom;

StudioSession::StudioSession(StudioModel &model, bool preview) : m_model(model), m_preview(preview || model.demo()) {
    connect(&model, &StudioModel::selectionChanged, this, [this] { if (!busy()) reset(); });
    reset();
}

void StudioSession::reset() {
    if (busy()) return;
    m_retry = m_failed = false;
    m_qualityChangeError.clear();
    m_deviceSaved = false;
    m_software = m_offerSoftware = false;
    m_device.reset(); m_app.reset(); setCatalog({}); m_pin.clear();
    m_displays = {}; m_displayOpen = m_displayBusy = false; m_displayError.clear(); m_displayTarget.clear();
    m_title = m_preview ? "离线演示" : "尚未连接";
    m_detail = m_preview ? "演示不会联系任何设备。" : QString{};
    emit changed();
}

QStringList StudioSession::apps() const {
    QStringList names;
    for (const auto &app : m_catalog.apps) names.append(app.name);
    return names;
}

void StudioSession::setCatalog(const Snapshot &snapshot) {
    const bool notify = !m_catalog.apps.isEmpty() || !snapshot.apps.isEmpty();
    m_catalog = snapshot;
    if (notify) emit catalogChanged();
}

void StudioSession::error(const QString &message) {
    m_failed = true; m_title = "未完成操作"; m_detail = message; m_pin.clear();
    emit changed();
}

bool StudioSession::begin(Operation operation, bool continuing) {
    if ((!continuing && busy()) || m_preview || m_model.editing()) return false;
#ifdef STUDIO_SESSION_FIXTURE
    const auto path = QStringLiteral("/program/fixture");
#else
    const auto path = StudioNative::executable();
#endif
    if (path.isEmpty()) {
        if (operation == Stream) emit connectionDiagnostic(Controller::Stage::CheckingClient, Controller::Outcome::ProcessStartFailed);
        error("未找到经过摘要核验的原生客户端。未向任何地址发送请求。");
        return false;
    }
    if (m_controller) {
        disconnect(m_controller, nullptr, this, nullptr);
        m_controller->deleteLater();
    }
    m_controller = new Controller(path, this);
    m_controller->setSessionConfig(m_accountConfig);
    m_tuning = {}; m_sample = {}; m_localAudio = true; m_tuningRead = false;
    m_clipboardStatus.clear();
    m_tuningPending.clear(); m_tuningError.clear(); m_autoRateError.clear();
    if (!continuing) m_liveMetrics = false;
    m_controller->setLiveMetrics(m_liveMetrics);
    connect(m_controller, &Controller::connectionDiagnostic, this, &StudioSession::connectionDiagnostic);
    connect(m_controller, &Controller::nativeCopySummary, this, &StudioSession::nativeCopySummary);
    connect(m_controller, &Controller::clipboardResult, this, [this](int status) {
        m_clipboardStatus = status == 200 ? "queued" : status == 404 ? "empty" :
            status == 422 ? "invalid" : "unavailable";
        emit changed();
    });
    connect(m_controller, &Controller::videoSample, this, [this](const QJsonObject &sample) {
        m_sample = sample; emit changed();
    });
    connect(m_controller, &Controller::tuningResult, this, [this](const QString &command, const QJsonObject &v, int status) {
        if (m_tuningPending != command) return;
        m_tuningPending.clear();
        const bool stoppedWithoutTarget = command == "auto_rate_off" && status == 408 && v["autoBitrate"] == false;
        if (command.startsWith("local_audio_")) {
            if (v["localAudio"].isBool()) m_localAudio = v["localAudio"].toBool();
        } else if (stoppedWithoutTarget) {
            m_tuning["autoBitrate"] = false;
            m_tuning.remove("percent");
            m_tuning.remove("encoderKbps");
            if (v["hostAudio"].isBool()) m_tuning["hostAudio"] = v["hostAudio"];
            m_tuningRead = true;
            m_autoRateError.clear();
        } else if (status == 200 || status == 501 || (status == 408 && !v.isEmpty())) {
            m_tuning = v; m_tuningRead = true;
        }
        if (status == 200 && (command == "read_tuning" || command.startsWith("auto_rate_"))) m_autoRateError.clear();
        m_tuningError = stoppedWithoutTarget ? "自动码率已关闭，未能确认主机编码目标" :
            status == 200 ? QString{} : status == 501 ? "被控电脑不支持此操作" : "未能确认设置，请刷新后重试";
        emit changed();
    });
    connect(m_controller, &Controller::tuningUpdated, this, [this](const QJsonObject &values, int status) {
        if (m_tuning.value("autoBitrate") != true) return;
        if (status == 200) {
            m_tuning["percent"] = values["percent"];
            m_tuning["encoderKbps"] = values["encoderKbps"];
            m_autoRateError.clear();
            const auto reason = values.value("autoBitrateReason").toString();
            if (!reason.isEmpty())
                emit automaticBitrateAdjustment(reason, values["percent"].toInt(), values["encoderKbps"].toInt());
        } else {
            m_autoRateError = "自动码率未能确认主机设置";
        }
        emit changed();
    });
    m_operation = operation;
    m_failed = m_stopping = m_confirm = m_retry = m_rendered = false;
    m_offerSoftware = false;
    m_pin.clear(); m_pairUuid.clear();
    m_model.lockSession(true);
    connect(m_controller, &Controller::verifiedSessionExitedBeforeRender, this, [this] {
        m_offerSoftware = m_operation == Stream && !m_stopping && !m_software && m_device && m_device->settings.record["decoder"] == "auto";
    });
    connect(m_controller, &Controller::notice, this, [this](const QString &title, const QString &detail, bool failed) {
        if (m_stopping || (m_failed && !failed)) return;
        if (accountSession() && title == "正在核实主机") {
            m_title = title; m_detail = "核对被控电脑的身份、当前会话和桌面应用。"; emit changed(); return;
        }
        if (failed) {
            if (accountSession()) {
                QString hint;
                if (m_rendered) hint = "远程连接已中断。请检查两端网络后重新连接。";
                else if (m_controller->sessionConnected()) hint = "已连接被控电脑，但未收到可显示的画面。请检查两端网络后重试；也可降低画质。";
                else if (detail.contains("身份") || detail.contains("认证") || detail.contains("证书"))
                    hint = "未能核实被控电脑的身份。请确认是预期设备，再重新连接。";
                else if (detail.contains("其他应用") || detail.contains("已改变"))
                    hint = "被控电脑上的桌面状态已改变。请确认远端状态后重新连接。";
                else hint = "未能建立远程连接。请确认对方已开启远控，并检查两端网络。";
                if (m_accountWithCode) hint += "若使用的是临时授权码，请向对方索取新码。";
                error(hint); return;
            }
            QString hint = "请检查被控电脑、配对授权和两端的网络，再重新核实。";
            if (detail.contains("身份") || detail.contains("认证") || detail.contains("证书")) hint = "身份核实未完成。请确认被控电脑和配对授权；没有接管其他设备。";
            else if (detail.contains("其他应用") || detail.contains("已改变")) hint = "设备或应用状态已改变。未强制接管，请重新核实应用目录。";
            else if (detail.contains("超时")) hint = "原生组件未在期限内响应。请检查被控电脑与网络后重试。";
            else if (title == "原生组件未完成" && m_offerSoftware)
                hint = "已核实设备和应用，但原生串流组件在确认首帧前退出。设备设置未更改。";
            error(hint); return;
        }
        if (title == "正在核实主机") m_pin.clear();
        if (m_title != title || m_detail != detail) {
            m_title = title; m_detail = detail; emit changed();
        }
    });
    connect(m_controller, &Controller::pairingPin, this, [this](const QString &pin) {
        if (m_operation != Pair || m_stopping || m_failed) return;
        m_pin = pin; m_title = "等待被控电脑授权"; m_detail = "请在你信任的被控电脑上输入此码。";
        emit changed();
    });
    connect(m_controller, &Controller::hostInspected, this, [this](const QString &address, const Snapshot &snapshot) {
        if (m_stopping || m_failed || !m_device || m_device->address != address) return;
        if (m_operation != Stream) setCatalog(snapshot);
        else if (!m_app) {
            setCatalog(snapshot);
            // The controller validates that there is exactly one desktop before launch.
            for (const auto &app : snapshot.apps)
                if (app.name.compare("Desktop", Qt::CaseInsensitive) == 0 || app.name == "桌面") m_app = app;
        }
    });
    connect(m_controller, &Controller::pairingComplete, this, [this](const QString &address, const QString &uuid) {
        if (m_operation == Pair && !m_stopping && m_device && m_device->address == address) m_pairUuid = uuid;
    });
    connect(m_controller, &Controller::resumeRequired, this, [this](const QString &, const QString &app) {
        if (m_stopping || m_failed) return;
        if (m_qualityChange && m_qualityChange->phase != QualityChange::Disconnecting) {
            m_controller->answerResume(true);
            return;
        }
        m_confirm = true; m_detail = "是否继续远端当前的「" + app + "」会话？取消将保留原状。"; emit changed();
    });
    connect(m_controller, &Controller::renderedChanged, this, [this](bool rendered) {
        if (m_rendered == rendered || !busy()) return;
        if (rendered && m_qualityChange && m_qualityChange->phase != QualityChange::Disconnecting) {
            if (m_qualityChange->phase == QualityChange::Restoring)
                m_qualityChangeError = "新画质未能生效，已恢复之前的分辨率和帧率。";
            m_qualityChange.reset();
        }
        m_rendered = rendered; emit changed();
#if defined(STUDIO_WORKBENCH_GUARDED_VIEWER) || defined(STUDIO_SESSION_FIXTURE)
        if (rendered && m_device && m_device->settings.record.value("auto_bitrate") == true) tune("auto_rate_on");
#endif
        if (rendered && qEnvironmentVariableIsSet("FARLOOM_VIEWPORT")) refreshDisplays();
    });
    connect(m_controller, &Controller::viewerPicture, this, [this] { emit viewerCommand("show"); });
    connect(m_controller, &Controller::viewerCommand, this, &StudioSession::viewerCommand);
    connect(m_controller, &Controller::displayPickerRequested, this, [this] {
        if (!m_rendered || m_stopping) return;
        m_displayOpen = true;
        m_displayBusy = false;
        refreshDisplays();
        emit controlsRequested();
    });
    connect(m_controller, &Controller::displayResult, this, [this](const QJsonArray &outputs, int status) {
        if ((!m_displayOpen && !qEnvironmentVariableIsSet("FARLOOM_VIEWPORT")) || m_stopping) return;
        m_displayBusy = false;
        if (status == 200 || status == 404) m_displays = outputs;
        if (status == 200) m_displayError.clear();
        else m_displayError = status == 501 ? "被控端暂不支持切屏" :
                status == 404 ? "屏幕已断开，请刷新" : "切屏未完成，请重试";
        m_displayTarget.clear();
        emit changed();
    });
    connect(m_controller, &Controller::completed, this, &StudioSession::finish);
    emit changed();
    return true;
}

void StudioSession::finish() {
    const auto operation = m_operation;
    if (m_qualityChange) {
        auto &change = *m_qualityChange;
        if (!m_stopping && change.phase == QualityChange::Disconnecting && m_controller->localDisconnectConfirmed() && !m_failed) {
            change.phase = QualityChange::Applying;
            if (resumeWithQuality(change.requested)) return;
        }
        if (!m_stopping && change.phase == QualityChange::Applying && !m_rendered) {
            change.phase = QualityChange::Restoring;
            if (resumeWithQuality(change.previous)) return;
        }
        if (!m_stopping) {
            m_qualityChangeError = "无法继续原远程会话，请检查被控电脑后重新连接。";
            error(m_qualityChangeError);
        }
        if (m_device) m_device->settings = change.previous;
        m_qualityChange.reset();
    }
    m_model.lockSession(false);
    if (m_stopping) {
        m_title = "本地操作已结束"; m_detail = "没有请求结束远端应用。";
    } else if (!m_failed && (operation == Pair || operation == Import)) {
        try {
            if (!m_device || m_catalog.uuid.isEmpty() || (operation == Pair && m_pairUuid != m_catalog.uuid))
                throw Error("未收到配对后的一致认证结果；设备未保存。");
            if (m_device->name == m_device->address.left(64) && !m_catalog.name.isEmpty()) {
                m_device->name = m_catalog.name.left(64);
                m_device->record["name"] = m_device->name;
            }
            m_model.rememberAuthenticated(*m_device, m_catalog.uuid);
            m_deviceSaved = true;
            m_title = "设备已保存"; m_detail.clear();
        } catch (const Error &problem) { error(QString::fromUtf8(problem.what())); }
    }
    if (m_failed && operation == Stream && m_app && !accountSession()) m_retry = true;
    if (m_failed || m_stopping || operation == Pair || operation == Import) {
        if (operation != Stream) setCatalog({});
    }
    m_operation = None;
    if (accountSession()) {
        m_accountConfig.clear(); m_accountWithCode = false; m_device.reset(); m_app.reset(); setCatalog({});
        emit accountFinished();
    }
    m_confirm = m_stopping = m_rendered = false;
    m_clipboardStatus.clear();
    m_pin.clear(); m_pairUuid.clear();
    m_displayOpen = m_displayBusy = false; m_displays = {}; m_displayError.clear(); m_displayTarget.clear();
    const bool quit = m_quit;
    m_quit = m_exit = false;
    emit changed();
    if (quit) emit safeToQuit();
}

void StudioSession::inspect() {
    if (busy() || m_preview) return;
    reset();
    try {
        m_device = m_model.currentForSession();
        if (begin(Inspect)) m_controller->inspect(*m_device);
    } catch (const Error &problem) { error(QString::fromUtf8(problem.what())); }
}

void StudioSession::connectDesktop() {
    if (busy() || m_preview) return;
    reset();
    try {
        m_device = m_model.currentForSession();
        if (begin(Stream)) m_controller->connectDesktop(*m_device);
    } catch (const Error &problem) { error(QString::fromUtf8(problem.what())); }
}
QJsonObject StudioSession::activeQuality() const {
    if (!m_device || !busy()) return {};
    const auto &q = m_qualityChange ? m_qualityChange->previous : m_device->settings;
    return {{"width",q.number("width")},{"height",q.number("height")},{"fps",q.number("fps")},
        {"bitrateKbps",q.number("bitrate_kbps")},{"hostAudio",q.record["audio_on_host"].toBool()},
        {"autoBitrate",q.record["auto_bitrate"].toBool()},{"autoBitrateFloorKbps",q.autoBitrateFloorKbps()}};
}

bool StudioSession::changeQuality(const QJsonObject &draft) {
    if (m_operation != Stream || !m_controller || !m_rendered || m_stopping || m_qualityChange ||
        m_exit || !m_device || !m_app || m_displayBusy || !m_tuningPending.isEmpty() || m_clipboardStatus == "sending")
        return false;
    m_qualityChangeError.clear();
    try {
        requireCurrent();
        auto record = m_device->settings.record;
        for (const auto *key : {"width", "height", "fps"}) record[key] = draft.value(key);
        const auto requested = Settings::fromRecord(record);
        const auto &current = m_device->settings;
        if (requested.record == current.record) return false;
        const int width = requested.number("width"), height = requested.number("height"), fps = requested.number("fps");
        const auto sizes = m_model.resolutions();
        const auto rates = m_model.frameRates();
        if ((width != current.number("width") || height != current.number("height")) &&
            std::none_of(sizes.cbegin(), sizes.cend(), [width, height](const QVariant &choice) {
                const auto row = choice.toMap();
                return !row.value("historical").toBool() && row.value("width").toInt() == width && row.value("height").toInt() == height;
            }))
            throw Error("请选择支持的分辨率。");
        if (fps != current.number("fps") && std::none_of(rates.cbegin(), rates.cend(), [fps](const QVariant &choice) {
                const auto row = choice.toMap();
                return !row.value("historical").toBool() && row.value("value").toInt() == fps;
            }))
            throw Error("请选择支持的帧率。");
        m_qualityChange = QualityChange{QualityChange::Disconnecting, current, requested};
        m_controller->cancel();
        emit changed();
        return true;
    } catch (const Error &problem) {
        m_qualityChangeError = QString::fromUtf8(problem.what());
        emit changed();
        return false;
    }
}

bool StudioSession::pasteClipboard() {
    if (!m_controller || !m_rendered || m_stopping || m_qualityChange || m_exit || m_clipboardStatus == "sending")
        return false;
    const bool submitted = m_controller->pasteClipboard();
    m_clipboardStatus = submitted ? "sending" : "unavailable";
    emit changed();
    return submitted;
}

bool StudioSession::resumeWithQuality(const Settings &settings) {
    if (!m_device || !m_app || !begin(Stream, true)) return false;
    auto device = *m_device;
    m_device->settings = settings;
    device.settings = settings;
    device.record["native_host_uuid"] = m_catalog.uuid;
    if (m_software) device.settings.record["decoder"] = "software";
    m_controller->resumeApplication(device, *m_app);
    return true;
}
bool StudioSession::connectAccount(const QJsonObject &host, const QString &config, const QJsonObject &quality, bool withCode) {
    if (busy() || m_preview || m_model.editing() || config.isEmpty()) return false;
    reset();
    try {
        auto prefs = Settings::profile("balanced").record;
        prefs["bitrate_kbps"] = 20000;
#if defined(STUDIO_WORKBENCH_GUARDED_VIEWER) || defined(STUDIO_SESSION_FIXTURE)
        const auto codec = qgetenv("FARLOOM_DESKTOP_CODEC_AB");
        if (!codec.isEmpty()) {
            if (codec != "h264" && codec != "hevc")
                throw Error("桌面编解码对照仅接受 h264 或 hevc，未启动查看器。");
            prefs["codec"] = codec == "h264" ? "H.264" : "HEVC";
            prefs["decoder"] = "hardware";
        }
#endif
        const auto address = normalizedAddress(host["address"].toString());
        if (!quality.isEmpty()) {
            for (const auto *key : {"width","height","fps"}) prefs[key] = quality[key];
            prefs["bitrate_kbps"] = quality["bitrateKbps"]; prefs["audio_on_host"] = quality["hostAudio"];
            if (quality.contains("autoBitrate")) prefs["auto_bitrate"] = quality["autoBitrate"];
            if (quality.contains("autoBitrateFloorKbps")) prefs["auto_bitrate_floor_kbps"] = quality["autoBitrateFloorKbps"];
        }
        m_device = Device::fromRecord({{"name",host["name"]},{"native_host_uuid",host["uuid"]},
            {"address",address},{"profile","balanced"},{"settings",prefs}});
        m_accountConfig = config;
        m_accountWithCode = withCode;
        if (begin(Stream)) { m_controller->connectDesktop(*m_device); return true; }
    } catch (const Error &problem) { error(QString::fromUtf8(problem.what())); }
    m_accountConfig.clear(); m_accountWithCode = false;
    return false;
}

QJsonObject StudioSession::displayState() const {
    return {{"open", m_displayOpen}, {"busy", m_displayBusy}, {"outputs", m_displays},
            {"error", m_displayError}, {"target", m_displayTarget}};
}
QJsonObject StudioSession::tuningState() const {
    return {{"read",m_tuningRead},{"values",m_tuning},{"localAudio",m_localAudio},{"pending",m_tuningPending},
            {"error",m_tuningError.isEmpty() ? m_autoRateError : m_tuningError},
            {"sample",m_liveMetrics ? m_sample : QJsonObject{}}};
}
bool StudioSession::tune(const QString &command, int percent) {
    if (!m_controller || !m_rendered || m_stopping || m_qualityChange || !m_tuningPending.isEmpty()) return false;
    if (command == "set_rate" && (!m_tuning.contains("percent") || m_tuning.value("autoBitrate") == true ||
                                  percent < 1 || percent > 100)) return false;
    if (command.startsWith("host_audio_") && !m_tuning.contains("hostAudio")) return false;
    if (!m_controller->tune(command, QString::number(percent))) {
        m_tuningError = "未能提交设置，请重试";
        emit changed();
        return false;
    }
    m_tuningPending = command; m_tuningError.clear(); emit changed(); return true;
}
void StudioSession::openDisplays() {
    if (!m_controller || !m_rendered || m_stopping || m_qualityChange || m_displayOpen) return;
    m_controller->displays("open_displays");
}
void StudioSession::refreshDisplays() {
    if (!m_controller || !m_rendered || (!m_displayOpen && !qEnvironmentVariableIsSet("FARLOOM_VIEWPORT")) || m_displayBusy || m_stopping || m_qualityChange) return;
    m_displayBusy = true; m_displayError.clear(); emit changed();
    m_controller->displays("read_displays");
}
void StudioSession::switchDisplay(const QString &id) {
    if (!m_controller || !m_rendered || (!m_displayOpen && !qEnvironmentVariableIsSet("FARLOOM_VIEWPORT")) || m_displayBusy || m_stopping || m_qualityChange) return;
    for (const auto &entry : m_displays) {
        const auto output = entry.toObject();
        if (output["id"].toString() != id || output["current"].toBool()) continue;
        m_displayBusy = true; m_displayTarget = id; m_displayError.clear(); emit changed();
        m_controller->displays("switch_display", id);
        return;
    }
}
void StudioSession::closeDisplays() {
    if (!m_displayOpen || !m_controller) return;
    m_displayOpen = m_displayBusy = false; m_displayTarget.clear();
    m_controller->displays("close_displays");
    emit changed();
}

void StudioSession::pair(const QString &name, const QString &address, bool existing) {
    if (busy() || m_preview) return;
    reset();
    try {
        auto settings = Settings::profile("balanced").record;
        settings["bitrate_kbps"] = 20000;
        const auto endpoint = normalizedAddress(address);
        if (m_model.selectSavedAddress(endpoint)) {
            m_deviceSaved = true;
            m_title = "设备已在列表中";
            emit changed();
            return;
        }
        m_device = Device::fromRecord({{"name",name.trimmed().isEmpty() ? endpoint.left(64) : name.trimmed()},
                                      {"address",endpoint},{"profile","balanced"},{"settings",settings}});
        m_model.requireNewAddress(m_device->address);
        if (begin(existing ? Import : Pair)) {
            if (existing) m_controller->inspect(*m_device); else m_controller->pair(*m_device);
        }
    } catch (const Error &problem) { error(QString::fromUtf8(problem.what())); }
}

void StudioSession::requireCurrent() const {
    if (accountSession() && m_device && !m_catalog.uuid.isEmpty() && m_device->record["native_host_uuid"] == m_catalog.uuid) return;
    const auto current = m_model.currentForSession();
    if (!m_device || current.record != m_device->record || m_catalog.uuid.isEmpty())
        throw Error("设备或配对记录已经改变，请重新核实。");
}

void StudioSession::startApp(const App &app, bool chooseSoftware) {
    try {
        requireCurrent();
        auto device = *m_device;
        device.record["native_host_uuid"] = m_catalog.uuid;
        if (chooseSoftware) m_software = true;
        if (m_software) device.settings.record["decoder"] = "software";
        m_app = app;
        if (begin(Stream)) m_controller->connectApplication(device, app);
    } catch (const Error &problem) { m_retry = false; setCatalog({}); error(QString::fromUtf8(problem.what())); }
}

void StudioSession::launch(int index) {
    if (busy() || m_preview || index < 0 || index >= m_catalog.apps.size()) return;
    startApp(m_catalog.apps.at(index));
}
void StudioSession::retry() {
    if (retryable() && m_app) startApp(*m_app);
}
void StudioSession::retryWithSoftware() {
    if (softwareRetryAvailable() && m_app) startApp(*m_app, true);
}
void StudioSession::setSoftwareDecoder(bool selected) {
    if (!canChooseSoftware() || m_software == selected) return;
    m_software = selected; emit changed();
}
void StudioSession::setLiveMetrics(bool enabled) {
    if (m_liveMetrics == enabled) return;
    m_liveMetrics = enabled;
    m_sample = {};
    if (m_controller) m_controller->setLiveMetrics(enabled);
    if (!enabled && m_title == "正在串流" && !m_detail.isEmpty()) {
        m_detail.clear();
        emit changed();
    }
}
void StudioSession::resume(bool accept) {
    if (!busy() || !m_confirm || m_stopping) return;
    if (!accept) { cancel(); return; }
    try { requireCurrent(); }
    catch (const Error &problem) {
        m_confirm = false; error(QString::fromUtf8(problem.what())); m_controller->answerResume(false); return;
    }
    m_confirm = false; emit changed(); m_controller->answerResume(true);
}
void StudioSession::cancel() {
    if (!busy() || m_stopping) return;
    m_stopping = true; m_confirm = false; m_pin.clear();
    m_title = "正在结束本地操作"; m_detail = "保留远端应用。"; emit changed();
    m_controller->cancel();
}
void StudioSession::requestExit() {
    if (!busy()) return;
    m_exit = true; emit changed(); emit showCloseConfirmation();
}
void StudioSession::answerExit(bool leave) {
    if (!m_exit) return;
    m_exit = false; m_quit = leave; emit changed();
    if (leave) cancel();
}
