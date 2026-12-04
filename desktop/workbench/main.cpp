#include <gtk/gtk.h>
#include "nativehost.h"
#include "account.h"
#include "updater.h"

#include "../console/discovery.h"
#include "../console/process.h"
#include "../studio/sessionnative.h"
#include "../studio/studiomodel.h"
#include "../studio/studiosession.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaEnum>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QSocketNotifier>
#include <unistd.h>
#include <cstdio>
#include <limits>
#include <sys/stat.h>

namespace {
void output(const QJsonObject &packet) {
    const auto line = QJsonDocument(packet).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fflush(stdout);
}


QJsonArray choices(const QVariantList &rows, bool resolutions = false) {
    QJsonArray output;
    for (const auto &row : rows) {
        const auto value = row.toMap();
        const auto key = resolutions ? QString("%1x%2").arg(value.value("width").toInt()).arg(value.value("height").toInt())
                                     : value.value("value").toString();
        output.append(QJsonObject{{"label", value.value("label").toString()}, {"value", key}});
    }
    return output;
}

class Workbench final : public QObject {
public:
    explicit Workbench(bool demo) : model({}, demo), session(model, demo), account(localHost.engine(),session,demo), demo(demo) {
        prefs = {{"theme", "system"}, {"solid", false}, {"reduceMotion", false}, {"contrast", false}};
        if (!demo) {
            QSettings settings(QSettings::IniFormat, QSettings::UserScope, "farloom", "workbench-appearance");
            const auto theme = settings.value("theme").toString();
            if (validTheme(theme)) prefs["theme"] = theme;
            for (const auto *key : {"solid", "reduceMotion", "contrast"}) prefs[key] = settings.value(key, false).toBool();
        }
        connect(&model, &StudioModel::devicesChanged, this, [this] { ++epoch; queue(); });
        connect(&model, &StudioModel::qualityChanged, this, [this] { queue(); });
        connect(&model, &StudioModel::errorChanged, this, [this] { queue(); });
        connect(&session, &StudioSession::changed, this, [this] { queue(); });
        connect(&session, &StudioSession::catalogChanged, this, [this] { queue(); });
        connect(&session, &StudioSession::viewerCommand, this, [](const QString &command) {
            output({{"viewer", command}});
        });
        if (qEnvironmentVariable("FARLOOM_SESSION_DIAGNOSTICS") == "1") {
            connect(&session, &StudioSession::connectionDiagnostic, this, [](FarLoom::Controller::Stage stage, FarLoom::Controller::Outcome outcome) {
                const auto stageName = QMetaEnum::fromType<FarLoom::Controller::Stage>().valueToKey(int(stage));
                const auto outcomeName = QMetaEnum::fromType<FarLoom::Controller::Outcome>().valueToKey(int(outcome));
                if (stageName && outcomeName)
                    output({{"diagnostic", QJsonObject{{"stage", QString::fromLatin1(stageName)}, {"outcome", QString::fromLatin1(outcomeName)}}}});
            });
            connect(&session, &StudioSession::nativeCopySummary, this, [](const QJsonObject &values) {
                output({{"nativeCopy", values}});
            });
            connect(&session, &StudioSession::automaticBitrateAdjustment, this,
                    [](const QString &reason, int percent, int encoderKbps) {
                output({{"automaticBitrateAdjustment", QJsonObject{
                    {"reason", reason}, {"percent", percent}, {"encoderKbps", encoderKbps}}}});
            });
        }
        auto *input = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
        connect(input, &QSocketNotifier::activated, this, [this, input] {
            char bytes[4096];
            auto count = ::read(STDIN_FILENO, bytes, sizeof(bytes));
            if (count <= 0) { input->setEnabled(false); qApp->quit(); return; }
            incoming.append(bytes, count);
            for (qsizetype end; (end = incoming.indexOf('\n')) >= 0;) {
                const auto line = incoming.left(end); incoming.remove(0, end + 1);
                if (line == "close") requestClose(); else message(line);
            }
            if (incoming.size() > 4096) qApp->quit();
        });
        connect(&session, &StudioSession::safeToQuit, &localHost, &WorkbenchHost::requestExit);
        connect(&localHost, &WorkbenchHost::safeToQuit, qApp, &QCoreApplication::quit, Qt::QueuedConnection);
        connect(&localHost, &WorkbenchHost::changed, this, [this] { queue(); });
        connect(&updater, &DesktopUpdater::changed, this, [this] { queue(); });
        connect(&account, &DesktopAccount::changed, this, [this] { queue(); });
        connect(&discovery, &FarLoom::Discovery::completed, this,
                [this](const QVector<FarLoom::DiscoveredDevice> &devices, const QString &error) {
            if (!nearby["busy"].toBool()) return;
            QJsonArray results;
            for (const auto &device : devices)
                results.append(QJsonObject{{"name", device.name}, {"address", device.address}});
            nearby = {{"busy", false}, {"results", results}, {"error", error}};
            queue();
        });
    }

private:
    void requestClose() {
        if (updater.installing()) { actionError = "安装完成后即可退出"; queue(); }
        else if (!session.busy()) localHost.requestExit();
        else session.requestExit();
    }
    static bool validTheme(const QString &theme) { return theme == "system" || theme == "light" || theme == "dark"; }
    QString deviceId(int index) const { return QString("%1:%2").arg(epoch).arg(index); }

    QJsonObject state() const {
        QJsonArray devices;
        const auto rows = model.devices();
        for (int i = 0; i < rows.size(); ++i) {
            const bool connected = i == model.selectedIndex() && session.rendered();
            QJsonObject device{{"id", deviceId(i)}, {"name", rows[i].toMap().value("name").toString()},
                               {"address", rows[i].toMap().value("address").toString()},
                               {"status", connected ? "已连接" : "已保存"}};
            if (connected) device["tone"] = "ready";
            devices.append(device);
        }
        gboolean dark = FALSE, animate = TRUE;
        char *theme = nullptr;
        g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, "gtk-theme-name", &theme,
                     "gtk-enable-animations", &animate, nullptr);
        const bool darkSystem = dark || QString::fromUtf8(theme).contains("dark", Qt::CaseInsensitive);
        g_free(theme);
        QJsonObject result{{"platform", "desktop"}, {"devices", devices}, {"demo", demo},
            {"localHost", demo ? QJsonObject{{"available", false}} : localHost.state()},
            {"update", updater.state()}, {"account",account.state()},
            {"nearbyEnabled", !demo}, {"nearby", nearby},
            {"darkSystem", darkSystem}, {"reduceSystem", !animate}, {"appearance", prefs},
            {"error", model.errorText().isEmpty() ? actionError : model.errorText()},
            {"session", QJsonObject{{"busy", session.busy()}, {"failed", session.failed()}, {"rendered", session.rendered()}, {"stopping", session.stopping()},
                {"confirmResume", session.confirmResume()}, {"exitRequested", session.exitRequested()}, {"retryable", session.retryable()},
                {"deviceSaved", session.deviceSaved()}, {"softwareDecoder", session.softwareDecoder()}, {"canChooseSoftware", session.canChooseSoftware()},
                {"softwareRetryAvailable", session.softwareRetryAvailable()}, {"title", session.title()}, {"detail", session.detail()},
                {"pin", session.pin()}, {"apps", QJsonArray::fromStringList(session.apps())},
                {"targetName",session.targetName()}, {"quality",session.activeQuality()},
                {"qualityChanging",session.reconfiguring()}, {"qualityError",session.qualityChangeError()},
                {"clipboardStatus",session.clipboardStatus()},
                {"displays", session.displayState()}, {"tuning", session.tuningState()}}}};
        if (!demo) {
            auto a = account.state();
            a["choices"] = QJsonObject{{"resolution",choices(model.resolutions(),true)},{"fps",choices(model.frameRates())},{"bitrate",choices(model.bitrates())}};
            result["account"] = a;
        }
        if (model.selectedIndex() >= 0) {
            result["selected"] = deviceId(model.selectedIndex());
            result["quality"] = QJsonObject::fromVariantMap(model.quality());
            if (model.editing()) result["qualityChoices"] = QJsonObject{
                {"resolution", choices(model.resolutions(), true)}, {"fps", choices(model.frameRates())}, {"bitrate", choices(model.bitrates())}};
        }
        return result;
    }

    void publish(int id = 0, bool ok = true) {
        if (!ready) return;
        const auto current = state();
        QJsonObject snapshot{{"state", current}};
        if (id) { snapshot["id"] = id; snapshot["ok"] = ok; }
        output(snapshot);
    }

    void queue() {
        if (queued || !ready) return;
        queued = true;
        QTimer::singleShot(0, this, [this] { queued = false; publish(); });
    }

    void clearNearby() {
        nearby = {};
        discovery.cancel();
    }

    void findNearby() {
        if (demo || session.busy() || model.editing() || nearby["busy"].toBool()) return;
        if (discovery.busy()) {
            nearby = {{"busy", false}, {"error", "上次查找正在停止，请重试。"}};
            return;
        }
        nearby = {{"busy", true}};
        discovery.start();
    }

    void message(const QByteArray &data) {
        if (data.size() > 4096) return;
        const auto packet = QJsonDocument::fromJson(data).object();
        const auto command = packet["action"].toString();
        const auto id = packet["id"].toInt();
        if (id <= 0 || (!ready && command != "ready")) return;
        if (command == "ready" && !ready) {
            ready = true;
            if (!demo) updater.startAutomaticChecks();
        }
        actionError.clear();
        bool ok = true;
        if (updater.installing() && command != "ready") {
            actionError = "系统正在安装更新，请稍候。";
            publish(id, false);
            return;
        }
        if (command == "ready") {}
        else if (command == "devices.refresh") { ok = model.refresh(); account.dispatch("account.refresh",{}); }
        else if (command == "account.copy") {
            const auto field = packet["field"].toString();
            const auto value = account.state().value(field).toString().toLatin1();
            ok = (field == "id" || field == "code") && !value.isEmpty();
            if (ok) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),value.constData(),value.size());
        }
        else if (command.startsWith("account.")) ok = !demo && account.dispatch(command,packet);
        else if (command == "device.select" || command == "device.rename" || command == "device.remove") {
            const auto device = packet["device"].toString();
            const int index = device.section(':', 1).toInt(&ok);
            ok = ok && device == deviceId(index);
            if (!ok) actionError = "设备列表已更新，请重新选择设备。";
            else if (command == "device.select") ok = model.selectDevice(index);
            else if (command == "device.remove") ok = model.removeDevice(index);
            else if (packet["name"].isString()) ok = model.renameDevice(index, packet["name"].toString());
            else { actionError = "设备名称无效。"; ok = false; }
        } else if (command == "quality.begin") ok = model.beginEdit();
        else if (command == "quality.cancel") model.cancelEdit();
        else if (command == "quality.apply") ok = model.applyQuality(packet["draft"].toObject());
        else if (command == "appearance.set") {
            auto next = packet["prefs"].toObject();
            ok = validTheme(next["theme"].toString()) && next["solid"].isBool() && next["reduceMotion"].isBool() && next["contrast"].isBool();
            if (ok) {
                prefs = {{"theme", next["theme"]}, {"solid", next["solid"]}, {"reduceMotion", next["reduceMotion"]}, {"contrast", next["contrast"]}};
                if (!demo) {
                    QSettings settings(QSettings::IniFormat, QSettings::UserScope, "farloom", "workbench-appearance");
                    for (auto i = prefs.begin(); i != prefs.end(); ++i) settings.setValue(i.key(), i.value().toVariant());
                }
            }
        } else if (command == "devices.discover") findNearby();
        else if (command == "devices.stopDiscovery") clearNearby();
        else if (command == "session.reset") { clearNearby(); session.reset(); }
        else if (command == "session.inspect") session.inspect();
        else if (command == "session.connect") session.connectDesktop();
        else if (command == "session.show") {
            ok = session.rendered() && !session.stopping();
            if (ok) output({{"viewer","show"}});
        }
        else if (command == "session.displays.open") session.openDisplays();
        else if (command == "session.displays.refresh") session.refreshDisplays();
        else if (command == "session.displays.close") session.closeDisplays();
        else if (command == "session.displays.switch") session.switchDisplay(packet["display"].toString());
        else if (command == "session.tune") ok = session.tune(packet["option"].toString(),packet["percent"].toInt());
        else if (command == "device.add" && packet["existing"].isBool()) {
            clearNearby();
            session.pair(packet["name"].toString(), packet["address"].toString(), packet["existing"].toBool());
        }
        else if (command == "session.launch") session.launch(packet["index"].toInt(-1));
        else if (command == "session.cancel") session.cancel();
        else if (command == "session.retry") session.retry();
        else if (command == "session.softwareRetry") session.retryWithSoftware();
        else if (command == "session.exit" && packet["value"].isBool()) session.answerExit(packet["value"].toBool());
        else if (command == "session.resume" && packet["value"].isBool()) session.resume(packet["value"].toBool());
        else if (command == "session.software" && packet["value"].isBool()) session.setSoftwareDecoder(packet["value"].toBool());
        else if (command == "session.metrics" && packet["value"].isBool()) session.setLiveMetrics(packet["value"].toBool());
        else if (command == "session.quality" && packet["draft"].isObject()) ok = session.changeQuality(packet["draft"].toObject());
        else if (command == "session.clipboardPaste") ok = id == std::numeric_limits<int>::max() && session.pasteClipboard();
        else if (command == "update.check") updater.check();
        else if (command == "update.download") updater.download();
        else if (command == "update.cancel") updater.cancel();
        else if (command == "update.install") {
            ok = !demo && !session.busy() && !localHost.active() && !localHost.state()["busy"].toBool();
            if (ok) updater.install();
            else actionError = "请先断开远控并停止本机被控服务，再安装更新。";
        }
        else if (command == "host.copy" && localHost.state()["ready"].toBool()) {
            const auto address = localHost.state()["address"].toString().toUtf8();
            gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), address.constData(), address.size());
        }
        else if (command.startsWith("host."))
            ok = !demo && (command == "host.exit" || (!session.busy() && !model.editing())) && localHost.dispatch(command, packet);
        else ok = false;
        publish(id, ok);
    }

    StudioModel model;
    StudioSession session;
    WorkbenchHost localHost;
    DesktopAccount account;
    DesktopUpdater updater;
    FarLoom::Discovery discovery;
    const bool demo;
    bool ready = false, queued = false;
    int epoch = 0;
    QJsonObject prefs, nearby;
    QString actionError;
    QByteArray incoming;
};
}

int main(int argc, char **argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--native-host-child") {
        ::umask(0077);
        return FarLoom::superviseNative(argc - 2, argv + 2);
    }
    if (argc > 1 && QByteArray(argv[1]) == "--native-child") return StudioNative::supervised(argc - 2, argv + 2);
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("farloom-workbench");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"demo", "使用内存中的演示设备，不联系真实主机"});
    parser.process(app);
    if (!gtk_init_check(nullptr, nullptr)) return 3;
    Workbench service(parser.isSet("demo"));
    return app.exec();
}
