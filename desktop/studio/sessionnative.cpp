#include "sessionnative.h"
#include "../console/process.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
#ifdef STUDIO_WORKBENCH_GUARDED_VIEWER
#include "runtime-pins.h"
const QByteArray nativeSha(FARLOOM_VIEWER_SHA);
constexpr qint64 nativeLimit = 64 * 1024 * 1024;
#else
const QByteArray nativeSha("35ea8605e7e1b3b0df81f13c68cfb096eccd30ec228caff3c1177d813a95b561");
constexpr qint64 nativeLimit = 16 * 1024 * 1024;
#endif
#ifdef STUDIO_WORKBENCH_GUARDED_VIEWER
const QByteArray launcherSha(FARLOOM_CLIENT_SHA);
const QByteArray consoleSha(FARLOOM_CONSOLE_SHA);
#else
const QByteArray launcherSha("4ab14c81d6a9845e32983250466af8e8df52efb2d25720775d565e3237ba4b35");
const QByteArray consoleSha("7f6c6bcfe8ff5399338a093fd83c0ebbe85d6bd364caeb7bb8c272dc6b695c5f");
#endif

bool check(QFile &file, const QByteArray &expected, qint64 maximum = 16 * 1024 * 1024) {
    const QFileInfo info(file);
    if (!info.isExecutable() || info.canonicalFilePath() != file.fileName()) return false;
    const int fd = ::open(QFile::encodeName(file.fileName()).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) { ::close(fd); return false; }
    struct stat metadata{};
    if (::fstat(fd, &metadata) || !S_ISREG(metadata.st_mode) || (metadata.st_mode & S_IWOTH) ||
        metadata.st_size <= 0 || metadata.st_size > maximum) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) && hash.result().toHex() == expected;
}

QStringList roots() {
    const QDir own(QFileInfo(QFileInfo("/proc/self/exe").symLinkTarget()).absolutePath());
    if (own.absolutePath().endsWith("/opt/farloom/bin")) return {QDir::cleanPath(own.filePath(".."))};
    if (own.absolutePath() == "/opt/farloom/bin") return {"/opt/farloom"};
    return {"/opt/farloom", QDir::cleanPath(own.filePath("../../frame-ref/rc7/unpacked/opt/farloom"))};
}

QString viewer(const QString &root) {
#ifdef STUDIO_WORKBENCH_GUARDED_VIEWER
    Q_UNUSED(root);
    return QFileInfo(QFileInfo("/proc/self/exe").symLinkTarget()).absolutePath() + "/moonlight-workbench";
#else
    return root + "/bin/moonlight";
#endif
}
}

QString StudioNative::consoleRuntime() {
    for (const auto &root : roots()) {
        QFile console(root + "/bin/farloom-console");
        if (console.exists() || QFileInfo(console).isSymLink()) return check(console, consoleSha) ? root : QString{};
    }
    return {};
}

QString StudioNative::executable() {
    for (const auto &root : roots()) {
        QFile launcher(root + "/bin/client"), native(viewer(root));
        if (check(launcher, launcherSha) && check(native, nativeSha, nativeLimit)) return viewer(root);
    }
    return {};
}

int StudioNative::supervised(int argc, char **argv) {
    if (argc < 4 || QFileInfo(QString("/proc/%1/exe").arg(::getppid())).symLinkTarget() !=
        QFileInfo("/proc/self/exe").symLinkTarget()) return 126;
    const auto target = QFile::decodeName(argv[0]);
    const auto action = QByteArray(argv[1]);
    if (!QList<QByteArray>{"capabilities","inspect","pair-host","start","resume"}.contains(action)) return 126;
    for (const auto &root : roots()) {
        if (target != viewer(root)) continue;
        QFile launcher(root + "/bin/client"), native(target);
        if (!check(launcher, launcherSha) || !check(native, nativeSha, nativeLimit)) continue;
        const auto names = QList<QByteArray>{"HOME","LANG","DISPLAY","WAYLAND_DISPLAY","XAUTHORITY","XDG_CONFIG_HOME",
            "XDG_DATA_HOME","XDG_RUNTIME_DIR","XDG_SESSION_TYPE","DBUS_SESSION_BUS_ADDRESS","PULSE_SERVER"};
        QList<QPair<QByteArray,QByteArray>> preserved;
        for (const auto &name : names)
            if (qEnvironmentVariableIsSet(name.constData())) preserved.append({name, qgetenv(name.constData())});
        const auto qpa = qgetenv("QT_QPA_PLATFORM");
        const auto viewport = qgetenv("FARLOOM_VIEWPORT");
        if (viewport.toULong() > 0 && viewport == QByteArray::number(viewport.toULong()))
            preserved.append({"FARLOOM_VIEWPORT", viewport});
        if (QList<QByteArray>{"offscreen","xcb","wayland"}.contains(qpa)) preserved.append({"QT_QPA_PLATFORM",qpa});
#ifdef STUDIO_WORKBENCH_GUARDED_VIEWER
        const auto floorValue = qgetenv("FARLOOM_AUTO_BITRATE_FLOOR_KBPS");
        const int floor = floorValue.toInt();
        if ((action == "start" || action == "resume") && floor >= 1 && floor <= 500000 &&
            floorValue == QByteArray::number(floor))
            preserved.emplaceBack("FARLOOM_AUTO_BITRATE_FLOOR_KBPS", floorValue);
#endif
#if defined(STUDIO_WORKBENCH_GUARDED_VIEWER) && FARLOOM_VIEWER_CUDA_SDL
        if ((action == "start" || action == "resume") && qgetenv("FARLOOM_LAB_CUDA_SDL") == "1")
            preserved.emplaceBack("FARLOOM_LAB_CUDA_SDL","1");
#endif
        const QList<QPair<QByteArray,QByteArray>> softwareDisplay{{"SDL_VIDEODRIVER","x11"},{"SDL_RENDER_DRIVER","software"},
            {"SDL_AUDIODRIVER","dummy"},{"QT_XCB_GL_INTEGRATION","none"},{"LIBGL_ALWAYS_SOFTWARE","1"},{"QT_QUICK_BACKEND","software"}};
        for (const auto &entry : softwareDisplay)
            if (qgetenv(entry.first.constData()) == entry.second) preserved.append(entry);
        if (::clearenv()) return 126;
        for (const auto &entry : preserved) if (!qputenv(entry.first.constData(), entry.second)) return 126;
        if (!qputenv("PATH","/usr/bin:/bin") || !qputenv("LD_LIBRARY_PATH",QFile::encodeName(root + "/lib")) ||
            !qputenv("QT_PLUGIN_PATH",QFile::encodeName(root + "/plugins")) ||
            !qputenv("QML2_IMPORT_PATH",QFile::encodeName(root + "/qml"))) return 126;
        auto fdPath = QByteArray("/proc/self/fd/") + QByteArray::number(native.handle());
        argv[0] = fdPath.data();
        ::umask(0077);
        return FarLoom::superviseNative(argc, argv);
    }
    return 126;
}
