#include "controller.h"
#include "hostmanager.h"
#include "model.h"
#include "process.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <sys/stat.h>
#include <unistd.h>
using namespace FarLoom;

int viewer(QCoreApplication &application) {
    Controller controller("/native/moonlight");
    auto settings = Settings::profile("relay").record;
    settings["decoder"] = "software";
    settings["stats"] = true;
    const auto device = Device::fromRecord({{"name", "Isolated native host"},
                                            {"address", "100.74.42.7"},
                                            {"profile", "relay"},
                                            {"settings", settings}});
    QJsonObject evidence;
    bool observed = false;
    bool failed = false;
    QObject::connect(&controller, &Controller::notice, &application,
                     [&](const QString &, const QString &detail, bool error) {
                         if (error) {
                             evidence["error"] = detail;
                             failed = true;
                         }
                     });
    QObject::connect(&controller, &Controller::renderedChanged, &application, [&](bool rendered) {
        if (!rendered || observed)
            return;
        observed = true;
        evidence["native_render_observed"] = true;
        QTimer::singleShot(1500, &application, [&] {
            // The server's software cursor is initially centered. Sample the
            // uniform test surface away from it on both actual X11 displays.
            auto *source = XOpenDisplay(":81");
            if (source) {
                auto *pixel =
                    XGetImage(source, DefaultRootWindow(source), 320, 200, 1, 1, AllPlanes, ZPixmap);
                if (pixel) {
                    evidence["actual_source_rgb"] =
                        QString("%1").arg(XGetPixel(pixel, 0, 0) & 0xffffff, 6, 16, QChar('0'));
                    XDestroyImage(pixel);
                }
                XCloseDisplay(source);
            }
            auto *display = XOpenDisplay(nullptr);
            if (!display) {
                failed = true;
                evidence["error"] = "private viewer X11 missing";
                controller.cancel();
                return;
            }
            const auto root = DefaultRootWindow(display);
            auto *image = XGetImage(display, root, 320, 200, 1, 1, AllPlanes, ZPixmap);
            if (!image) {
                failed = true;
                evidence["error"] = "private viewer pixel unavailable";
            } else {
                const auto pixel = XGetPixel(image, 0, 0);
                QJsonArray colors;
                for (int x : {100, 320, 640, 960, 1180}) {
                    auto *sample = XGetImage(display, root, x, 200, 1, 1, AllPlanes, ZPixmap);
                    if (sample) {
                        colors.append(
                            QString("%1").arg(XGetPixel(sample, 0, 0) & 0xffffff, 6, 16, QChar('0')));
                        XDestroyImage(sample);
                    }
                }
                evidence["viewer_samples"] = colors;
                Window unusedParent, unusedRoot, *windows = nullptr;
                unsigned count = 0;
                QJsonArray mapped;
                if (XQueryTree(display, root, &unusedRoot, &unusedParent, &windows, &count))
                    for (unsigned i = 0; i < count; ++i) {
                        XWindowAttributes attrs;
                        if (XGetWindowAttributes(display, windows[i], &attrs) &&
                            attrs.map_state == IsViewable)
                            mapped.append(QJsonObject{{"x", attrs.x},
                                                      {"y", attrs.y},
                                                      {"width", attrs.width},
                                                      {"height", attrs.height}});
                    }
                if (windows)
                    XFree(windows);
                evidence["mapped_windows"] = mapped;
                const int red = (pixel >> 16) & 255, green = (pixel >> 8) & 255, blue = pixel & 255;
                evidence["source_rgb"] = "e02020";
                evidence["viewer_rgb"] = QString("%1").arg(pixel & 0xffffff, 6, 16, QChar('0'));
                if (std::abs(red - 224) > 12 || std::abs(green - 32) > 12 || std::abs(blue - 32) > 12) {
                    failed = true;
                    evidence["error"] = "actual remote pixel differs from isolated source";
                }
                XDestroyImage(image);
            }
            XCloseDisplay(display);
            controller.cancel();
        });
    });
    QObject::connect(&controller, &Controller::completed, &application, [&] { application.quit(); });
    QTimer::singleShot(0, &application, [&] { controller.connectDesktop(device); });
    QTimer::singleShot(30000, &application, [&] {
        failed = true;
        evidence["error"] = "media deadline";
        controller.cancel();
    });
    application.exec();
    const auto output = QJsonDocument(evidence).toJson();
    if (::write(STDOUT_FILENO, output.constData(), output.size()) != output.size())
        return 2;
    return !observed || failed ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc > 1 &&
        (QByteArray(argv[1]) == "--native-host-child" || QByteArray(argv[1]) == "--native-child")) {
        ::umask(0077);
        return superviseNative(argc - 2, argv + 2);
    }
    QCoreApplication application(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--viewer")
        return viewer(application);
    const QString profile = "/home/lab/config/farloom/host";
    HostManager manager(profile, "/opt/farloom");
    QProcess pairing, media;
    QJsonObject result{
        {"scope",
         "isolated native HostManager and actual Sunshine; synthetic X11; no physical/WAN acceptance"}};
    QByteArray events, identity, certificate;
    QString pin, hostUuid, clientUuid;
    int phase = 0;
    bool queryPending = false, approved = false, done = false;
    auto hash = [](const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            throw Error("integration evidence missing");
        return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
    };
    const auto fail = [&](const QString &error) {
        if (done)
            return;
        done = true;
        result["error"] = error;
        manager.stop();
        pairing.terminate();
        media.terminate();
        application.exit(1);
    };
    QObject::connect(&manager, &HostManager::notice, &application, [&](const QString &message, bool error) {
        if (error)
            fail(message);
    });
    QObject::connect(&manager, &HostManager::changed, &application, [&] {
        if (done || !manager.ready() || manager.busy())
            return;
        if (phase == 0) {
            result["automatic_bootstrap"] = true;
            result["selected_address"] = manager.address();
            HostManager competing(profile, "/opt/farloom");
            bool rejected = false;
            QObject::connect(&competing, &HostManager::notice, &application,
                             [&](const QString &, bool error) { rejected |= error; });
            competing.start("tailnet");
            if (!rejected || competing.active() || !manager.ready()) {
                fail("ownership lock did not protect the running host");
                return;
            }
            result["competing_owner_rejected"] = true;
            identity = hash(profile + "/local-identity.json");
            certificate = hash(profile + "/sunshine/credentials/cacert.pem");
            phase = 1;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("XDG_CONFIG_HOME", "/home/lab/pair-client");
            pairing.setProcessEnvironment(env);
            pairing.setStandardErrorFile(QProcess::nullDevice());
            pairing.start("/native/moonlight", {"pair-host", manager.address(), "--control-stdin",
                                                "--request-id", "native-host-integration"});
        } else if (phase == 3 && !queryPending) {
            queryPending = true;
            manager.refreshClients();
        }
    });
    QObject::connect(&pairing, &QProcess::readyReadStandardOutput, &application, [&] {
        events += pairing.readAllStandardOutput();
        while (events.contains('\n')) {
            const auto index = events.indexOf('\n');
            const auto event = jsonObject(events.left(index));
            events.remove(0, index + 1);
            if (event["state"] == "pairing_pin") {
                pin = event["pin"].toString();
                hostUuid = event["host_uuid"].toString();
            }
            if (event["state"] == "failed")
                fail(event["error"].toString());
        }
    });
    QTimer poll;
    poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &application, [&] {
        if (phase == 1 && !pin.isEmpty() && !approved && !manager.busy() && !queryPending) {
            queryPending = true;
            manager.refreshPairings();
        }
    });
    poll.start();
    QObject::connect(&manager, &HostManager::pairings, &application, [&](const QJsonArray &rows) {
        queryPending = false;
        if (rows.isEmpty())
            return;
        if (rows.size() != 1) {
            fail("unexpected pairing request count");
            return;
        }
        approved = true;
        const auto code = pin;
        pin.clear();
        manager.approve(rows[0].toObject()["id"].toString(), code);
    });
    QObject::connect(&pairing, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &application,
                     [&](int code, QProcess::ExitStatus status) {
                         if (done)
                             return;
                         if (code || status != QProcess::NormalExit) {
                             fail("native pairing did not complete");
                             return;
                         }
                         result["native_first_pairing"] = true;
                         auto env = pairing.processEnvironment();
                         env.insert("DISPLAY", ":82");
                         env.insert("QT_QPA_PLATFORM", "xcb");
                         env.insert("SDL_VIDEODRIVER", "x11");
                         env.insert("SDL_RENDER_DRIVER", "software");
                         media.setProcessEnvironment(env);
                         media.setStandardErrorFile("/tmp/native-viewer.log");
                         media.start(QCoreApplication::applicationFilePath(), {"--viewer"});
                     });
    QObject::connect(&media, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &application,
                     [&](int code, QProcess::ExitStatus status) {
                         if (done)
                             return;
                         const auto bytes = media.readAllStandardOutput();
                         if (code || status != QProcess::NormalExit) {
                             result["media"] = QJsonDocument::fromJson(bytes).object();
                             fail("native controller/media integration failed");
                             return;
                         }
                         result["media"] = jsonObject(bytes);
                         phase = 2;
                         manager.stop();
                     });
    QObject::connect(&manager, &HostManager::stopped, &application, [&] {
        if (done)
            return;
        if (phase == 2) {
            phase = 3;
            manager.start("tailnet");
        } else if (phase == 5) {
            done = true;
            result["passed"] = true;
            application.quit();
        }
    });
    QObject::connect(&manager, &HostManager::clients, &application, [&](const QJsonArray &rows) {
        queryPending = false;
        if (phase == 3) {
            if (rows.size() != 1 || hash(profile + "/local-identity.json") != identity ||
                hash(profile + "/sunshine/credentials/cacert.pem") != certificate) {
                fail("restart did not preserve identity and pairing");
                return;
            }
            result["restart_preserved_identity_and_pairing"] = true;
            clientUuid = rows[0].toObject()["uuid"].toString();
            phase = 4;
            manager.revoke(clientUuid);
        } else if (phase == 4) {
            if (!rows.isEmpty()) {
                fail("selected revocation not confirmed");
                return;
            }
            result["selected_client_revoked"] = true;
            phase = 5;
            manager.stop();
        }
    });
    QTimer::singleShot(0, &application, [&] { manager.start("tailnet"); });
    QTimer::singleShot(90000, &application, [&] { fail("native host integration exceeded deadline"); });
    const int code = application.exec();
    manager.stop();
    if (pairing.state() != QProcess::NotRunning) {
        pairing.kill();
        pairing.waitForFinished(2000);
    }
    if (media.state() != QProcess::NotRunning) {
        media.kill();
        media.waitForFinished(2000);
    }
    const auto bytes = QJsonDocument(result).toJson();
    if (::write(STDOUT_FILENO, bytes.constData(), bytes.size()) != bytes.size())
        return 2;
    return code;
}
