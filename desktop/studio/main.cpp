#include "studiomodel.h"
#include "studiosession.h"
#include "sessionnative.h"
#include <QCommandLineParser>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickStyle>
#include <QQuickView>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

class Appearance final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY changed)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY changed)
    Q_PROPERTY(bool solidSurfaces READ solidSurfaces WRITE setSolidSurfaces NOTIFY changed)
    Q_PROPERTY(bool highContrast READ highContrast WRITE setHighContrast NOTIFY changed)
public:
    explicit Appearance(bool demo) {
        values.insert("darkMode", true);
        if (!demo) {
            settings = std::make_unique<QSettings>(QSettings::IniFormat, QSettings::UserScope, "farloom", "studio-appearance");
            for (const auto &key : {"darkMode", "reducedMotion", "solidSurfaces", "highContrast"})
                values.insert(key, settings->value(key, values.value(key)).toBool());
        }
    }
    bool darkMode() const { return values.value("darkMode"); }
    bool reducedMotion() const { return values.value("reducedMotion"); }
    bool solidSurfaces() const { return values.value("solidSurfaces"); }
    bool highContrast() const { return values.value("highContrast"); }
    void setDarkMode(bool value) { set("darkMode", value); }
    void setReducedMotion(bool value) { set("reducedMotion", value); }
    void setSolidSurfaces(bool value) { set("solidSurfaces", value); }
    void setHighContrast(bool value) { set("highContrast", value); }
signals:
    void changed();
private:
    void set(const QString &key, bool value) {
        if (values.value(key) == value) return;
        values.insert(key, value);
        if (settings) settings->setValue(key, value);
        emit changed();
    }
    QHash<QString, bool> values;
    std::unique_ptr<QSettings> settings;
};

class ConsoleLauncher final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QString errorText READ errorText NOTIFY failed)
public:
    explicit ConsoleLauncher(bool demo) : m_demo(demo) {}
    bool available() const { return !m_demo; }
    QString errorText() const { return error; }
    Q_INVOKABLE bool openConsole() {
        const auto runtime = available() ? StudioNative::consoleRuntime() : QString{};
        if (runtime.isEmpty()) return fail("无法核验原生控制台。请检查远岚组件是否匹配。");
        QProcessEnvironment environment;
        const auto original = QProcessEnvironment::systemEnvironment();
        for (const auto &name : {"HOME", "LANG", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_CONFIG_HOME",
                                 "XDG_DATA_HOME", "XDG_RUNTIME_DIR", "XDG_SESSION_TYPE", "DBUS_SESSION_BUS_ADDRESS"})
            if (original.contains(name)) environment.insert(name, original.value(name));
        environment.insert("PATH", "/usr/bin:/bin");
        environment.insert("FARLOOM_RUNTIME", runtime);
        environment.insert("LD_LIBRARY_PATH", runtime + "/lib");
        environment.insert("QT_PLUGIN_PATH", runtime + "/plugins");
        environment.insert("QML2_IMPORT_PATH", runtime + "/qml");
        if (QGuiApplication::platformName() == "offscreen") environment.insert("QT_QPA_PLATFORM", "offscreen");
        QProcess console;
        console.setProgram(runtime + "/bin/farloom-console");
        console.setArguments({"--no-host"});
        console.setWorkingDirectory(runtime + "/bin");
        console.setProcessEnvironment(environment);
        if (!console.startDetached()) return fail("控制台未能启动。");
        QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
        return true;
    }
signals:
    void failed();
private:
    bool fail(const QString &message) { error = message; emit failed(); return false; }
    const bool m_demo;
    QString error;
};

bool saveDemoView(QQuickView &view, const QString &directory, const QString &name) {
    QImage image = view.grabWindow();
    if (image.isNull() || image.size() != view.size()) {
        const auto scene = view.contentItem()->grabToImage(view.size());
        if (scene) {
            QEventLoop wait;
            QTimer deadline;
            deadline.setSingleShot(true);
            QObject::connect(&deadline, &QTimer::timeout, &wait, &QEventLoop::quit);
            QObject::connect(scene.data(), &QQuickItemGrabResult::ready, &wait, &QEventLoop::quit);
            deadline.start(1500);
            wait.exec();
            image = scene->image();
        }
    }
    if (image.isNull() || image.size() != view.size()) {
        qWarning() << "No complete private Qt surface:" << image.size() << "expected" << view.size();
        return false;
    }
    QSet<QRgb> colors;
    for (int row = 0; row < image.height(); row += 10)
        for (int col = 0; col < image.width(); col += 10) colors.insert(image.pixel(col, row));
    if (colors.size() < 16) { qWarning() << "No rendered scene: only" << colors.size() << "sample colors"; return false; }
    QFile file(QDir(directory).filePath(name + ".png"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || !image.save(&file, "PNG")) {
        qWarning() << "Could not create screenshot:" << file.errorString();
        return false;
    }
    return true;
}

#ifdef STUDIO_REVIEW
bool writeLibraryFixture(const QString &path);
bool checkHandoff(QQuickView &view, StudioModel &model);
int reviewDemo(QQuickView &view, StudioModel &model, QObject &prefs, const QString &directory, bool empty, bool large, bool library);
#endif

int main(int argc, char **argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--native-child") return StudioNative::supervised(argc - 2, argv + 2);
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName("farloom-studio");
    QGuiApplication::setApplicationDisplayName("远岚工作台");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"demo", "只使用内存中的演示设备与外观，不读取真实设备库"});
    parser.addOption({"capture", "仅在离屏软件演示时，在现有目录中新建 overview.png", "directory"});
    parser.addOption({"size", "工作台窗口尺寸，例如 1180x800", "widthxheight"});
#ifdef STUDIO_REVIEW
    parser.addOption({"review", "在隔离的演示窗口中检查真实交互并保存截图", "directory"});
    parser.addOption({"empty-fixture", "为离屏演示验证创建全新的临时空设备库"});
    parser.addOption({"large-fixture", "在离屏演示验证中使用 18pt 应用字体"});
    parser.addOption({"library-fixture", "为离屏演示创建十三台合成设备，检验分页"});
    parser.addOption({"check-handoff", "仅离屏测试：从临时空库显式打开已核验的控制台"});
#endif
    parser.process(app);
    const bool demo = parser.isSet("demo");
    bool capturing = parser.isSet("capture");
    QString directory = parser.value("capture");
    QString storePath;
    bool memoryStore = demo;
#ifdef STUDIO_REVIEW
    const bool review = parser.isSet("review");
    const bool empty = parser.isSet("empty-fixture");
    const bool large = parser.isSet("large-fixture");
    const bool library = parser.isSet("library-fixture");
    const bool handoff = parser.isSet("check-handoff");
    std::unique_ptr<QTemporaryDir> scratch;
    if (handoff) {
        if (demo || capturing || review || empty || large || library || QGuiApplication::platformName() != "offscreen" ||
            qEnvironmentVariable("QT_QUICK_BACKEND") != "software") return 2;
        scratch = std::make_unique<QTemporaryDir>();
        if (!scratch->isValid()) return 2;
        qputenv("XDG_CONFIG_HOME", scratch->path().toUtf8());
        storePath = scratch->filePath("devices.json");
    }
    if (large) {
        if (!demo || !review || empty || library) return 2;
        auto font = QGuiApplication::font();
        font.setPointSize(18);
        QGuiApplication::setFont(font);
    }
    if (empty || library) {
        if (!demo || !review || (empty && library)) return 2;
        scratch = std::make_unique<QTemporaryDir>();
        if (!scratch->isValid()) return 2;
        storePath = scratch->filePath("devices.json");
        if (library && !writeLibraryFixture(storePath)) return 2;
        memoryStore = false;
    }
    if (review) {
        if (capturing) return 2;
        capturing = true;
        directory = parser.value("review");
    }
#endif
    if (!parser.positionalArguments().isEmpty() || (capturing && !demo)) return 2;
    if (capturing && (QGuiApplication::platformName() != "offscreen" ||
                      qEnvironmentVariable("QT_QUICK_BACKEND") != "software" ||
                      !QFileInfo(directory).isDir() || QFileInfo(directory).isSymLink())) return 2;
    QSize size(1180, 800);
    if (parser.isSet("size")) {
        const auto match = QRegularExpression("^(\\d{3,4})x(\\d{3,4})$").match(parser.value("size"));
        if (!match.hasMatch()) return 2;
        size = QSize(match.captured(1).toInt(), match.captured(2).toInt());
        if (size.width() < 360 || size.height() < 440 || size.width() > 3072 || size.height() > 2160) return 2;
    }
    StudioModel model(storePath, memoryStore);
    StudioSession session(model, demo);
    Appearance prefs(demo);
    ConsoleLauncher launcher(demo);
    QQuickStyle::setStyle("Basic");
    QQuickView view;
    class CloseGuard final : public QObject {
    public:
        explicit CloseGuard(StudioSession &flow) : session(flow) {}
        bool eventFilter(QObject *, QEvent *event) override {
            if (event->type() != QEvent::Close || !session.busy()) return false;
            event->ignore(); session.requestExit(); return true;
        }
        StudioSession &session;
    } closeGuard(session);
    view.installEventFilter(&closeGuard);
    QObject::connect(&session, &StudioSession::safeToQuit, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    view.setTitle("远岚工作台");
    view.setMinimumSize(QSize(360, 440));
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.rootContext()->setContextProperty("studio", &model);
    view.rootContext()->setContextProperty("studioSession", &session);
    view.rootContext()->setContextProperty("studioPrefs", &prefs);
    view.rootContext()->setContextProperty("studioLauncher", &launcher);
    view.setSource(QUrl("qrc:/studio/Main.qml"));
    if (view.status() != QQuickView::Ready || !view.rootObject()) return 3;
    view.resize(size);
    view.show();
#ifdef STUDIO_REVIEW
    if (handoff) QTimer::singleShot(450, &app, [&] {
        if (!checkHandoff(view, model)) app.exit(5);
        else QTimer::singleShot(2000, &app, [] { QCoreApplication::exit(6); });
    });
#endif
    if (capturing) {
        QTimer::singleShot(450, &app, [&] {
#ifdef STUDIO_REVIEW
            if (review) { app.exit(reviewDemo(view, model, prefs, directory, empty, large, library)); return; }
#endif
            app.exit(saveDemoView(view, directory, "overview") ? 0 : 4);
        });
    }
    return app.exec();
}

#include "main.moc"
