#define main consoleApplicationMain
#include "main.cpp"
#undef main
#include <QtTest>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
class StartupEnvironment {
public:
    explicit StartupEnvironment(const QString &directory) {
        for (const auto &name : {"XDG_CONFIG_HOME", "FARLOOM_RUNTIME", "DISPLAY", "XDG_SESSION_TYPE"})
            previous.insert(name,qgetenv(name));
        qputenv("XDG_CONFIG_HOME",directory.toUtf8());
        qputenv("FARLOOM_RUNTIME",(directory+"/missing-runtime").toUtf8());
        qputenv("DISPLAY",":native-startup-test");qputenv("XDG_SESSION_TYPE","x11");
    }
    ~StartupEnvironment() {
        for (auto it=previous.cbegin();it!=previous.cend();++it)
            if(it.value().isNull())qunsetenv(it.key().constData());else qputenv(it.key().constData(),it.value());
    }
private:
    QMap<QByteArray,QByteArray> previous;
};
QPushButton *caption(QWidget *parent,const QString &name) {
    for(auto *button:parent->findChildren<QPushButton *>())if(button->text()==name)return button;
    return nullptr;
}
QString nativeFixture() {
    return QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../tests/console-tests");
}
void preview(QWidget &widget,const QString &name) {
    const auto target=qEnvironmentVariable("FARLOOM_UI_PREVIEW");
    if(!target.isEmpty())QVERIFY(widget.grab().save(QFileInfo(target).dir().filePath(name)));
}
}

class ConsoleUiTests final : public QObject {
    Q_OBJECT
private slots:
    void customPaletteSeparatesFocusPressAndSelection() {
        const auto original = QApplication::palette();
        struct RestorePalette {
            QPalette value;
            ~RestorePalette() { QApplication::setPalette(value); }
        } restore{original};
        auto contrast = original;
        for (const auto role : {QPalette::Window, QPalette::Base, QPalette::Button})
            contrast.setColor(role, Qt::black);
        for (const auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
            contrast.setColor(role, Qt::white);
        contrast.setColor(QPalette::Highlight, Qt::yellow);
        contrast.setColor(QPalette::HighlightedText, Qt::black);
        QApplication::setPalette(contrast);
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/native-runtime");
        panel.resize(360,440);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *start = caption(&panel, "启动本机远控");
        auto *back = caption(&panel, "返回我的设备");
        QVERIFY(start && back && start->isEnabled());
        back->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(back->hasFocus());
        const QPoint inner(9, start->height()/2);
        QCOMPARE(start->grab().toImage().pixelColor(inner), QColor(Qt::yellow));
        start->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(start->hasFocus());
        QCOMPARE(start->grab().toImage().pixelColor(1,inner.y()), QColor(Qt::white));
        QTest::mousePress(start,Qt::LeftButton,Qt::NoModifier,inner);
        QCOMPARE(start->grab().toImage().pixelColor(inner), QColor(Qt::white));
        QTest::mouseRelease(start,Qt::LeftButton,Qt::NoModifier,QPoint(-5,-5));
        QVERIFY(!panel.serviceActive());
        QVERIFY(!QFileInfo::exists(directory.filePath("host")));
        QCOMPARE(panel.width(),360);
        preview(panel,"host-compact-high-contrast.png");
    }
    void deviceActivationFocusesDetailsAndFailureCanRetry() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","工作电脑"},{"address","desk.local"},{"profile","balanced"}}));
        qputenv("FARLOOM_TEST_TRACE",directory.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","untrusted");
        Console window(store.path(),nativeFixture());window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *devices=window.findChild<QListWidget *>("deviceList");auto *connect=window.findChild<QPushButton *>("connectAction");
        auto *cancel=window.findChild<QPushButton *>("cancelAction");auto *controller=window.findChild<Controller *>();
        QVERIFY(devices&&connect&&cancel&&controller);
        devices->setFocus();QTest::keyClick(devices,Qt::Key_Return);
        QTRY_VERIFY(connect->hasFocus());QVERIFY(!controller->busy());QVERIFY(!QFile::exists(directory.filePath("trace")));
        QTest::keyClick(connect,Qt::Key_Space);
        QVERIFY(controller->busy());QVERIFY(!devices->isEnabled());QVERIFY(cancel->isVisible());QVERIFY(!connect->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!controller->busy(),5000);
        QCOMPARE(connect->text(),QString("重新连接"));QVERIFY(connect->isEnabled());QVERIFY(connect->hasFocus());
        auto *status=window.findChild<QLabel *>("connectionStatus");auto *scroll=window.findChild<QScrollArea *>("deviceDetails");
        QVERIFY(scroll->viewport()->rect().contains(status->mapTo(scroll->viewport(),QPoint(0,0))));
        preview(window,"console-failure-wide.png");
        const auto light=QApplication::palette();auto dark=light;
        dark.setColor(QPalette::Window,QColor("#171a1e"));dark.setColor(QPalette::WindowText,QColor("#e9edf1"));
        dark.setColor(QPalette::Base,QColor("#24272d"));dark.setColor(QPalette::AlternateBase,QColor("#20242a"));
        dark.setColor(QPalette::Text,QColor("#e9edf1"));dark.setColor(QPalette::Button,QColor("#30353c"));
        dark.setColor(QPalette::PlaceholderText,QColor("#a9b3be"));
        dark.setColor(QPalette::ButtonText,QColor("#f2f4f7"));dark.setColor(QPalette::Highlight,QColor("#6cabf7"));
        dark.setColor(QPalette::HighlightedText,QColor("#101820"));dark.setColor(QPalette::Mid,QColor("#67717b"));
        dark.setColor(QPalette::Midlight,QColor("#3c4550"));dark.setColor(QPalette::Dark,QColor("#14181d"));
        QSignalSpy done(controller,&Controller::completed);connect->click();QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        QFile trace(directory.filePath("trace"));QVERIFY(trace.open(QIODevice::ReadOnly));QCOMPARE(trace.readAll().count("capabilities\n"),2);
        QCOMPARE(store.devices().first().settings.number("bitrate_kbps"),18000);
        window.close();
        QApplication::setPalette(dark);
        {
            Console darkWindow(store.path(),nativeFixture());darkWindow.show();QVERIFY(QTest::qWaitForWindowExposed(&darkWindow));
            darkWindow.findChild<QPushButton *>("connectAction")->click();
            QTRY_VERIFY_WITH_TIMEOUT(!darkWindow.findChild<Controller *>()->busy(),5000);
            preview(darkWindow,"console-failure-dark.png");darkWindow.close();
        }
        QApplication::setPalette(light);
    }
    void escapeCancelsPendingInspectionAndRestoresFocus() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","书房电脑"},{"address","desk.local"},{"profile","balanced"}}));
        qputenv("FARLOOM_TEST_TRACE",directory.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","stubborn-child");
        const auto original=QApplication::font();auto large=original;large.setPointSizeF(original.pointSizeF()*1.7);QApplication::setFont(large);
        Console window(store.path(),nativeFixture());window.resize(480,840);window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *connect=window.findChild<QPushButton *>("connectAction");auto *cancel=window.findChild<QPushButton *>("cancelAction");
        auto *controller=window.findChild<Controller *>();QVERIFY(connect&&cancel&&controller);
        connect->click();QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(directory.filePath("trace.child")),5000);
        QVERIFY(cancel->isVisible());QVERIFY(cancel->isEnabled());QVERIFY(cancel->hasFocus());
        auto *scroll=window.findChild<QScrollArea *>("deviceDetails");QCOMPARE(scroll->horizontalScrollBar()->maximum(),0);
        QVERIFY(scroll->viewport()->rect().contains(cancel->mapTo(scroll->viewport(),cancel->rect().center())));
        preview(window,"console-connecting-compact-large.png");
        QTest::keyClick(cancel,Qt::Key_Escape);QTRY_VERIFY_WITH_TIMEOUT(!controller->busy(),5000);
        QVERIFY(connect->isVisible());QVERIFY(connect->hasFocus());QVERIFY(!cancel->isVisible());
        QFile trace(directory.filePath("trace"));QVERIFY(trace.open(QIODevice::ReadOnly));QCOMPARE(trace.readAll(),QByteArray("capabilities\ninspect\n"));
        preview(window,"console-cancelled-compact-large.png");
        window.close();QApplication::setFont(original);
    }
    void escapeDismissesResumeConfirmationWithoutStartingSession() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","工作电脑"},{"address","desk.local"},{"profile","balanced"}}));
        qputenv("FARLOOM_TEST_TRACE",directory.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","busy-cancel");
        Console window(store.path(),nativeFixture());window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QPushButton *>("connectAction")->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QMessageBox *>()!=nullptr,5000);
        auto *dialog=window.findChild<QMessageBox *>();QVERIFY(dialog->isVisible());
        QTest::keyClick(dialog,Qt::Key_Escape);QTRY_VERIFY_WITH_TIMEOUT(!window.findChild<Controller *>()->busy(),5000);
        QFile trace(directory.filePath("trace"));QVERIFY(trace.open(QIODevice::ReadOnly));QCOMPARE(trace.readAll(),QByteArray("capabilities\ninspect\n"));
        window.close();
    }
    void applicationSelectionNamesTheRealAction() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","工作电脑"},{"address","desk.local"},{"profile","balanced"}}));
        qputenv("FARLOOM_TEST_TRACE",directory.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","catalog");
        Console window(store.path(),nativeFixture());window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QPushButton *>("checkAction")->click();QTRY_VERIFY_WITH_TIMEOUT(!window.findChild<Controller *>()->busy(),5000);
        auto *apps=window.findChild<QComboBox *>("remoteApplications");auto *connect=window.findChild<QPushButton *>("connectAction");
        QVERIFY(apps);QCOMPARE(apps->count(),2);apps->setCurrentIndex(apps->findData(19));
        QCOMPARE(connect->text(),QString("打开应用"));QVERIFY(connect->accessibleDescription().contains("Office"));
        apps->setCurrentIndex(apps->findData(1));QCOMPARE(connect->text(),QString("进入桌面"));
        preview(window,"console-device-wide.png");
        connect->click();auto *cancel=window.findChild<QPushButton *>("cancelAction");
        QTRY_COMPARE_WITH_TIMEOUT(cancel->text(),QString("断开连接"),5000);
        QTest::keyClick(cancel,Qt::Key_Escape);QTRY_VERIFY_WITH_TIMEOUT(!window.findChild<Controller *>()->busy(),5000);
        QVERIFY(connect->hasFocus());QVERIFY(!cancel->isVisible());
        window.close();
    }
    void longFailureKeepsRetryVisibleAndFullDiagnosticReadable() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","工作电脑"},{"address","desk.local"},{"profile","balanced"}}));
        qputenv("FARLOOM_TEST_TRACE",directory.filePath("trace").toUtf8());qputenv("FARLOOM_TEST_SCENARIO","long-error");
        Console window(store.path(),nativeFixture());window.resize(480,700);window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *connect=window.findChild<QPushButton *>("connectAction");connect->click();
        QTRY_VERIFY_WITH_TIMEOUT(!window.findChild<Controller *>()->busy(),5000);
        auto *scroll=window.findChild<QScrollArea *>("deviceDetails");
        QVERIFY(scroll->viewport()->rect().contains(connect->mapTo(scroll->viewport(),connect->rect().center())));
        auto *diagnostics=window.findChild<QPushButton *>("connectionDiagnostics");QVERIFY(diagnostics->isVisible());
        diagnostics->click();auto *dialog=window.findChild<QDialog *>("connectionDiagnosticDialog");QVERIFY(dialog&&dialog->isVisible());
        auto *text=dialog->findChild<QPlainTextEdit *>();QVERIFY(text&&text->isReadOnly());QCOMPARE(text->toPlainText(),QString("Connection unavailable. ").repeated(50));
        QTest::keyClick(dialog,Qt::Key_Escape);QTRY_VERIFY(window.findChild<QDialog *>("connectionDiagnosticDialog")==nullptr);
        QFile trace(directory.filePath("trace"));QVERIFY(trace.open(QIODevice::ReadOnly));QCOMPARE(trace.readAll(),QByteArray("capabilities\ninspect\n"));
        preview(window,"console-long-failure-compact.png");window.close();
    }
    void addDialogIsSingleAndCancellableAtLargeFont() {
        QTemporaryDir directory;
        const auto previous = QApplication::font();
        auto large = previous;
        large.setPointSizeF(large.pointSizeF() * 1.7);
        QApplication::setFont(large);
        Console window(directory.filePath("devices.json"), "/missing/native-client");
        window.resize(720, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QPushButton *add = nullptr;
        for (auto *button : window.findChildren<QPushButton *>())
            if (button->text() == "添加设备") add = button;
        QVERIFY(add);
        add->click();
        QTRY_COMPARE(window.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
        auto *dialog = window.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(dialog->isVisible());
        QVERIFY(dialog->isModal());
        add->click();
        QCOMPARE(window.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
        for (auto *button : dialog->findChildren<QPushButton *>()) {
            QVERIFY2(button->width() >= button->minimumSizeHint().width(), qPrintable(button->text()));
        }
        if (!qEnvironmentVariable("FARLOOM_UI_PREVIEW").isEmpty())
            QVERIFY(dialog->grab().save(qEnvironmentVariable("FARLOOM_UI_PREVIEW")));
        dialog->reject();
        QTRY_VERIFY(window.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).isEmpty());
        QVERIFY(!QFileInfo::exists(directory.filePath("devices.json")));
        QApplication::setFont(previous);
    }
    void hostPanelDoesNotStartServiceWithoutConsent() {
        QTemporaryDir directory;
        const auto original=QApplication::font();auto large=original;large.setPointSizeF(original.pointSizeF()*1.7);QApplication::setFont(large);
        HostPanel panel(directory.filePath("host"),"/missing/private-runtime");panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));QVERIFY(!panel.serviceActive());
        for(auto *button:panel.findChildren<QPushButton *>())QVERIFY2(button->width()>=button->minimumSizeHint().width(),qPrintable(button->text()));
        QVERIFY(!QFileInfo::exists(directory.filePath("host")));
        if(!qEnvironmentVariable("FARLOOM_UI_PREVIEW").isEmpty())QVERIFY(panel.grab().save(QFileInfo(qEnvironmentVariable("FARLOOM_UI_PREVIEW")).dir().filePath("host-panel-large.png")));
        panel.hide();QVERIFY(!panel.serviceActive());QApplication::setFont(original);
    }
    void automaticPreparationIsDeferredAndFailureCanRetryInSamePanel() {
        QTemporaryDir directory;StartupEnvironment environment(directory.path());
        Console window(directory.filePath("devices.json"),"/missing/native-client",true);
        QVERIFY(window.findChildren<HostPanel *>().isEmpty());
        QVERIFY(!QFileInfo::exists(directory.filePath("farloom/host")));
        window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTRY_COMPARE(window.findChildren<HostPanel *>().size(),1);
        auto *panel=window.findChild<HostPanel *>();auto *status=window.findChild<QLabel *>("localHostStatus");
        QVERIFY(panel);QVERIFY(status);QVERIFY(!panel->isVisible());
        QTRY_VERIFY(status->text().contains("未完成"));QVERIFY(status->text().contains("重试"));
        QVERIFY(!panel->serviceActive());
        QVERIFY(!QFileInfo::exists(directory.filePath("farloom/host/local-identity.json")));
        auto *manager=panel->findChild<HostManager *>();QVERIFY(manager);QSignalSpy notices(manager,&HostManager::notice);
        caption(&window,"本机被控")->click();QVERIFY(panel->isVisible());
        caption(panel,"启动本机远控")->click();QVERIFY(!notices.isEmpty());
        QCOMPARE(window.findChildren<HostPanel *>().size(),1);QVERIFY(!panel->serviceActive());
        const auto lock=directory.filePath("farloom/host/owner.lock");
        const int fd=::open(QFile::encodeName(lock),O_RDWR|O_NOFOLLOW);QVERIFY(fd>=0);
        QCOMPARE(::flock(fd,LOCK_EX|LOCK_NB),0);::close(fd);
        panel->hide();window.close();QVERIFY(!window.isVisible());
    }
    void acceptedCloseCancelsQueuedAutomaticPreparation() {
        QTemporaryDir directory;StartupEnvironment environment(directory.path());
        Console window(directory.filePath("devices.json"),"/missing/native-client",true);
        window.show();QVERIFY(window.close());
        QCoreApplication::processEvents();
        QVERIFY(window.findChildren<HostPanel *>().isEmpty());
        QVERIFY(!QFileInfo::exists(directory.filePath("farloom/host")));
    }
    void automaticPreparationRespectsExistingOwnerAndIdentity() {
        QTemporaryDir directory;StartupEnvironment environment(directory.path());
        const auto profile=directory.filePath("farloom/host");QVERIFY(QDir().mkpath(profile));
        QVERIFY(QFile::setPermissions(profile,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        QFile identity(profile+"/local-identity.json");QVERIFY(identity.open(QIODevice::WriteOnly));
        identity.write("existing identity must remain unchanged");identity.close();
        const int fd=::open(QFile::encodeName(profile+"/owner.lock"),O_RDWR|O_CREAT|O_NOFOLLOW,0600);QVERIFY(fd>=0);
        QCOMPARE(::flock(fd,LOCK_EX|LOCK_NB),0);
        Console window(directory.filePath("devices.json"),"/missing/native-client",true);window.show();
        auto *status=window.findChild<QLabel *>("localHostStatus");QVERIFY(status);
        QTRY_VERIFY(status->text().contains("另一个窗口"));
        QVERIFY(!window.findChild<HostPanel *>()->serviceActive());
        QVERIFY(identity.open(QIODevice::ReadOnly));QCOMPARE(identity.readAll(),QByteArray("existing identity must remain unchanged"));
        window.close();::close(fd);
    }
    void advancedEntryEditsOnlySelectedDeviceAndRefreshes() {
        QTemporaryDir directory;DeviceStore store(directory.filePath("devices.json"));
        store.add(Device::fromRecord({{"name","First"},{"address","first.local"},{"profile","balanced"}}));
        store.add(Device::fromRecord({{"name","Second"},{"address","second.local"},{"profile","balanced"}}));
        Console window(store.path(),"/missing/native-client");window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *devices=window.findChild<QListWidget *>();QVERIFY(devices);devices->setCurrentRow(1);
        auto *button=caption(&window,"高级连接设置");QVERIFY(button);QVERIFY(button->isEnabled());button->click();
        auto *dialog=window.findChild<AdvancedSettingsDialog *>();QVERIFY(dialog);button->click();
        QCOMPARE(window.findChildren<AdvancedSettingsDialog *>().size(),1);
        auto *codec=dialog->findChild<QComboBox *>("codec");QVERIFY(codec);codec->setCurrentIndex(codec->findData("HEVC"));
        dialog->accept();
        QTRY_VERIFY(window.findChildren<AdvancedSettingsDialog *>().isEmpty());
        QCOMPARE(store.devices()[0].settings.record["codec"],QJsonValue("H.264"));
        QCOMPARE(store.devices()[1].settings.record["codec"],QJsonValue("HEVC"));
        QCOMPARE(devices->currentRow(),1);
        window.close();
    }
};

int main(int argc, char **argv) {
    if(argc>1 && QByteArray(argv[1])=="--native-child")return superviseNative(argc-2,argv+2);
    QApplication application(argc, argv);
    ConsoleUiTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "ui-tests.moc"
