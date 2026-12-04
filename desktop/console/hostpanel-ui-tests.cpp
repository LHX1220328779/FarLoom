#define main consoleApplicationMain
#include "main.cpp"
#undef main
#include <QtTest>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QAbstractItemView>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
QPushButton *button(QWidget *parent,const QString &caption) {
    for(auto *item:parent->findChildren<QPushButton*>())if(item->text()==caption)return item;
    return nullptr;
}
}
class HostPanelUiTests final : public QObject {
    Q_OBJECT
    QFont originalFont=QApplication::font();
private slots:
    void cleanup() { QApplication::setFont(originalFont); }
    void compactMainHeaderKeepsAllLabelsReadable() {
        QTemporaryDir directory;
        const auto original=QApplication::font();
        for(double scale:{1.0,1.7,2.0,3.0}) {
            auto large=original;large.setPointSizeF(original.pointSizeF()*scale);QApplication::setFont(large);
            Console window(directory.filePath("devices.json"),"/missing/native");
            window.resize(480,700);window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            qInfo()<<"scale"<<scale<<"width"<<window.width()<<"minimum"<<window.minimumSizeHint();
            if(scale==2.0&&!qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW").isEmpty())
                QVERIFY(window.grab().save(qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW")+"/main-compact-large.png"));
            for(const auto &caption:{"添加设备","本机被控","刷新列表"}) {
                auto *item=button(&window,caption);QVERIFY(item);
                QVERIFY2(item->width()>=item->minimumSizeHint().width(),qPrintable(caption));
                QVERIFY(window.rect().contains(QRect(item->mapTo(&window,QPoint(0,0)),item->size())));
            }
            if(scale==3.0&&!qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW").isEmpty())
                QVERIFY(window.grab().save(qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW")+"/main-compact-3x.png"));
            QVERIFY2(window.width()<=480,"Main header imposes a wider minimum than the compact window");
        }
        QApplication::setFont(original);
    }
    void hostPanelSingletonAndFailedPreparationReleaseLock() {
        QTemporaryDir directory;
        qputenv("XDG_CONFIG_HOME",directory.path().toUtf8());
        qputenv("FARLOOM_RUNTIME",directory.filePath("missing-runtime").toUtf8());
        Console window(directory.filePath("devices.json"),"/missing/native");
        window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
        button(&window,"本机被控")->click();
        auto *panel=window.findChild<HostPanel*>(QString(),Qt::FindDirectChildrenOnly);QVERIFY(panel);
        button(&window,"本机被控")->click();
        QCOMPARE(window.findChildren<HostPanel*>(QString(),Qt::FindDirectChildrenOnly).size(),1);
        QVERIFY(!panel->serviceActive());
        auto *manager=panel->findChild<HostManager*>();QVERIFY(manager);
        QSignalSpy stopped(manager,&HostManager::stopped),notices(manager,&HostManager::notice);
        button(panel,"启动本机远控")->click();
        QTRY_VERIFY(!manager->active()&&!manager->busy());
        QVERIFY(!notices.isEmpty());
        QVERIFY(!QFileInfo::exists(directory.filePath("farloom/host/local-identity.json")));
        const auto lockPath=directory.filePath("farloom/host/owner.lock");
        if(QFileInfo::exists(lockPath)) {
            int fd=::open(QFile::encodeName(lockPath),O_RDWR|O_NOFOLLOW);QVERIFY(fd>=0);
            QCOMPARE(::flock(fd,LOCK_EX|LOCK_NB),0);::close(fd);
        }
        button(panel,"返回我的设备")->click();QVERIFY(!panel->isVisible());
        button(&window,"本机被控")->click();QVERIFY(panel->isVisible());
        panel->reject();QVERIFY(!panel->isVisible());
        window.close();QVERIFY(!window.isVisible());
    }
    void pairDialogCancelsAndClearsPinAtLargeFont() {
        QTemporaryDir directory;
        const auto original=QApplication::font();auto large=original;large.setPointSizeF(original.pointSizeF()*2);QApplication::setFont(large);
        HostPanel panel(directory.filePath("host"),"/missing/runtime");panel.resize(480,650);panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *manager=panel.findChild<HostManager*>();QVERIFY(manager);
        const auto rows = HostManager::parsePairings(
            {{"pairings", QJsonArray{QJsonObject{{"id", QString(32, 'a')}, {"name", "测试电脑"}}}}});
        emit manager->pairings(rows);
        auto *dialog=panel.findChild<QDialog*>(QString(),Qt::FindDirectChildrenOnly);QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        emit manager->pairings(rows);QCOMPARE(panel.findChildren<QDialog*>(QString(),Qt::FindDirectChildrenOnly).size(),1);
        auto *pin=dialog->findChild<QLineEdit*>();QVERIFY(pin);
        QCOMPARE(pin->echoMode(),QLineEdit::Password);
        pin->setText("123");QVERIFY(!button(dialog,"批准此设备")->isEnabled());
        pin->setText("1234");QVERIFY(button(dialog,"批准此设备")->isEnabled());
        for(auto *item:dialog->findChildren<QPushButton*>())QVERIFY(item->width()>=item->minimumSizeHint().width());
        if(!qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW").isEmpty())
            QVERIFY(dialog->grab().save(qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW")+"/host-approve-large.png"));
        button(dialog,"取消")->click();QCOMPARE(pin->text(),QString());
        QTRY_VERIFY(panel.findChildren<QDialog*>(QString(),Qt::FindDirectChildrenOnly).isEmpty());
        QVERIFY(!panel.serviceActive());QVERIFY(!QFileInfo::exists(directory.filePath("host")));
        QApplication::setFont(original);
    }
    void revokeRequiresChoiceAndPreservesWholeIdentity() {
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/runtime");
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *manager = panel.findChild<HostManager *>();
        QVERIFY(manager);
        QSignalSpy requested(&panel, &HostPanel::revokeRequested);
        const QString first = "11111111-1111-4222-8333-4444deadbeef";
        const QString second = "22222222-1111-4222-8333-4444deadbeef";
        const QString third = "33333333-1111-4222-8333-44447a12c091";
        const QJsonObject office{{"name", "书房电脑"}, {"uuid", first}};
        const QJsonObject otherOffice{{"name", "书房电脑"}, {"uuid", second}};
        const QJsonObject thirdOffice{{"name", "书房电脑"}, {"uuid", third}};
        const auto openClients = [&](QJsonArray clients) {
            emit manager->clients(HostManager::parseClients({{"named_certs", clients}}));
            return panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        };
        auto *dialog = openClients({office, otherOffice, thirdOffice});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        auto *choices = dialog->findChild<QComboBox *>();
        auto *revoke = button(dialog, "解除所选设备配对");
        auto *cancel = button(dialog, "取消");
        QVERIFY(choices && revoke && cancel);
        QCOMPARE(choices->currentIndex(), -1);
        QVERIFY(!choices->placeholderText().isEmpty());
        QVERIFY(!revoke->isEnabled() && !revoke->isDefault() && cancel->isDefault());
        const auto secondLabel = choices->itemText(1);
        QVERIFY(choices->itemText(0) != secondLabel && secondLabel.contains("书房电脑"));
        QVERIFY(choices->itemText(2).contains(third.right(8)));
        QCOMPARE(choices->itemData(1, Qt::AccessibleDescriptionRole).toString(), second);
        QTest::mouseClick(revoke, Qt::LeftButton);
        QCOMPARE(requested.count(), 0);
        QTest::mouseClick(choices, Qt::LeftButton, Qt::NoModifier,
                          QPoint(choices->width() - 8, choices->height() / 2));
        auto *view = choices->view();
        QTRY_VERIFY(view->isVisible());
        QTest::keyClick(view, Qt::Key_Home);
        QTest::keyClick(view, Qt::Key_Down);
        QCOMPARE(view->currentIndex().row(), 1);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(choices->currentIndex(), 1);
        QVERIFY(revoke->isEnabled());
        QCOMPARE(choices->currentData().toString(), second);
        if (!qEnvironmentVariableIsEmpty("FARLOOM_HOST_UI_PREVIEW"))
            QVERIFY(dialog->grab().save(qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW") + "/same-name-selected.png"));
        QSignalSpy cancelled(dialog, &QDialog::rejected);
        QTRY_VERIFY(!view->isVisible());
        QVERIFY(cancel->isDefault() && !revoke->isDefault());
        cancel->setFocus();
        QTest::keyClick(cancel, Qt::Key_Return);
        QTRY_COMPARE(cancelled.count(), 1);
        QCOMPARE(requested.count(), 0);
        QTRY_VERIFY(panel.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).isEmpty());

        dialog = openClients({otherOffice, thirdOffice, office});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        choices = dialog->findChild<QComboBox *>();
        QVERIFY(choices);
        QCOMPARE(choices->itemText(0), secondLabel);
        QCOMPARE(choices->currentIndex(), -1);
        choices->setFocus();
        QTest::keyClick(choices, Qt::Key_Home);
        QCOMPARE(choices->currentData().toString(), second);
        revoke = button(dialog, "解除所选设备配对");
        for (auto key : {Qt::Key_Return, Qt::Key_Escape}) {
            QTest::mouseClick(revoke, Qt::LeftButton);
            auto *confirm = dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
            QVERIFY(confirm && QTest::qWaitForWindowExposed(confirm));
            auto *identity = confirm->findChild<QLabel *>("confirmedDevice");
            QVERIFY(identity && identity->isVisible());
            QCOMPARE(identity->textFormat(), Qt::PlainText);
            QCOMPARE(identity->text(), QString("书房电脑\n") + second);
            QVERIFY(button(confirm, "取消")->isDefault() && !button(confirm, "确认解除配对")->isDefault());
            if (key == Qt::Key_Return && !qEnvironmentVariableIsEmpty("FARLOOM_HOST_UI_PREVIEW"))
                QVERIFY(confirm->grab().save(qEnvironmentVariable("FARLOOM_HOST_UI_PREVIEW") + "/revoke-confirmation.png"));
            QTest::keyClick(confirm, key);
            QTRY_VERIFY(!dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly));
            QCOMPARE(requested.count(), 0);
            QCOMPARE(choices->currentData().toString(), second);
            QCOMPARE(dialog->focusWidget(), revoke);
        }
        QTest::mouseClick(revoke, Qt::LeftButton);
        auto *confirm = dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(confirm && QTest::qWaitForWindowExposed(confirm));
        QTest::mouseClick(button(confirm, "确认解除配对"), Qt::LeftButton);
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.takeFirst().at(0).toString(), second);
        QTRY_VERIFY(panel.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).isEmpty());

        dialog = openClients({office});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        choices = dialog->findChild<QComboBox *>();
        QVERIFY(choices);
        QCOMPARE(choices->currentData().toString(), first);
        QCOMPARE(choices->currentText(), QString("书房电脑"));
        QVERIFY(button(dialog, "解除所选设备配对")->isEnabled() && button(dialog, "取消")->isDefault());
        QTest::keyClick(dialog, Qt::Key_Escape);
        QCOMPARE(requested.count(), 0);
        QVERIFY(!panel.serviceActive() && !QFileInfo::exists(directory.filePath("host")));
    }
    void pendingSelectionClearsCodeAndRefusesAmbiguousNames() {
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/runtime");
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *manager = panel.findChild<HostManager *>();
        QVERIFY(manager);
        const auto request = [](QChar fill, const QString &name) {
            return QJsonObject{{"id", QString(32, fill)}, {"name", name}};
        };
        const QJsonArray raw{request('a', "Office"), request('b', " office "), request('c', "书房"), request('d', "起居室")};
        emit manager->pairings(HostManager::parsePairings({{"pairings", raw}}));
        auto *dialog = panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        auto *choices = dialog->findChild<QComboBox *>();
        auto *pin = dialog->findChild<QLineEdit *>();
        auto *approve = button(dialog, "批准此设备");
        auto *alias = dialog->findChildren<QLineEdit *>().last();
        QVERIFY(choices && pin && approve && alias != pin);
        QCOMPARE(choices->currentIndex(), -1);
        QVERIFY(!pin->isEnabled() && !approve->isEnabled() && !alias->isEnabled());
        QSignalSpy accepted(dialog, &QDialog::accepted);
        choices->setFocus();
        QTest::keyClick(choices, Qt::Key_Home);
        QCOMPARE(choices->currentIndex(), 0);
        QVERIFY(!pin->isEnabled() && !approve->isEnabled());
        bool visibleReason = false;
        for (auto *label : dialog->findChildren<QLabel *>())
            visibleReason |= label->isVisible() && label->text().contains("请求同名");
        QVERIFY(visibleReason);
        QTest::mouseClick(approve, Qt::LeftButton);
        QCOMPARE(accepted.count(), 0);
        QTest::keyClick(choices, Qt::Key_End);
        QVERIFY(pin->isEnabled() && !approve->isEnabled());
        QTest::mouseClick(pin, Qt::LeftButton);
        QTest::keyClicks(pin, "0000");
        QTest::keyClicks(alias, "Office-2");
        QVERIFY(approve->isEnabled());
        choices->setFocus();
        QTest::keyClick(choices, Qt::Key_Up);
        QCOMPARE(choices->currentData().toString(), QString(32, 'c'));
        QVERIFY(pin->text().isEmpty() && alias->text().isEmpty() && !approve->isEnabled() && pin->isEnabled());
        QTest::keyClicks(pin, "0000");
        QVERIFY(approve->isEnabled());
        QTest::keyClick(choices, Qt::Key_Home);
        QVERIFY(pin->text().isEmpty() && !approve->isEnabled() && !pin->isEnabled());
        QTest::keyClick(dialog, Qt::Key_Escape);
        QCOMPARE(accepted.count(), 0);
        QTRY_VERIFY(panel.findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly).isEmpty());
        emit manager->pairings(HostManager::parsePairings({{"pairings", raw}}));
        dialog = panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        choices = dialog->findChild<QComboBox *>();
        pin = dialog->findChild<QLineEdit *>();
        QVERIFY(choices && pin);
        QSignalSpy submitted(dialog, &QDialog::accepted);
        choices->setFocus();
        QTest::keyClick(choices, Qt::Key_End);
        QCOMPARE(choices->currentData().toString(), QString(32, 'd'));
        QTest::keyClicks(pin, "0000");
        QTest::mouseClick(button(dialog, "批准此设备"), Qt::LeftButton);
        QCOMPARE(submitted.count(), 1);
        QVERIFY(pin->text().isEmpty());
        QVERIFY(!panel.serviceActive() && !QFileInfo::exists(directory.filePath("host")));
    }
    void approvalAliasIsOptionalAndEnterCancels() {
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/runtime");
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *manager = panel.findChild<HostManager *>();
        QVERIFY(manager);
        const auto rows = HostManager::parsePairings(
            {{"pairings", QJsonArray{QJsonObject{{"id", QString(32, 'a')}, {"name", "roth"}}}}});
        emit manager->pairings(rows);
        auto *dialog = panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        const auto fields = dialog->findChildren<QLineEdit *>();
        QCOMPARE(fields.size(), 2);
        auto *pin = fields.first();
        auto *alias = fields.last();
        auto *approve = button(dialog, "批准此设备");
        auto *cancel = button(dialog, "取消");
        QVERIFY(approve && cancel && cancel->isDefault() && !approve->isDefault());
        QCOMPARE(alias->accessibleName(), QString("本机备注"));
        QSignalSpy accepted(dialog, &QDialog::accepted), rejected(dialog, &QDialog::rejected);
        QTest::keyClicks(pin, "4321");
        QVERIFY(alias->text().isEmpty() && approve->isEnabled());
        for (const auto &invalid : QStringList{" 书房", "书房 ", QString(33, 'x'), "两个\u202e方向", "🚫"}) {
            alias->setText(invalid);
            QVERIFY(!approve->isEnabled());
        }
        alias->setFocus();
        alias->setText("书房 2-Desk");
        QVERIFY(approve->isEnabled() && !approve->isDefault() && cancel->isDefault());
        QTest::keyClick(alias, Qt::Key_Return);
        QCOMPARE(rejected.count(), 1);
        QCOMPARE(accepted.count(), 0);
        QVERIFY(alias->text().isEmpty() && pin->text().isEmpty());
    }
    void savedNameCannotImpersonateGeneratedLabel() {
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/runtime");
        panel.show();
        auto *manager = panel.findChild<HostManager *>();
        QVERIFY(manager);
        const QJsonArray rows{
            QJsonObject{{"uuid", QString(32, 'a')}, {"name", "Desk"}},
            QJsonObject{{"uuid", QString(32, 'b')}, {"name", "Desk"}},
            QJsonObject{{"uuid", QString(32, 'c')}, {"name", "aaaaaaaa · Desk"}}};
        emit manager->clients(HostManager::parseClients({{"named_certs", rows}}));
        auto *dialog = panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        auto *choices = dialog->findChild<QComboBox *>();
        QVERIFY(choices);
        for (int index = 0; index < rows.size(); ++index)
            QCOMPARE(choices->itemText(index), rows[index].toObject()["uuid"].toString() + " · " + rows[index].toObject()["name"].toString());
    }
    void temporaryAccessRequiresFreshStateAndExplicitConsent() {
        QTemporaryDir directory;
        HostPanel panel(directory.filePath("host"), "/missing/runtime");
        panel.show();
        auto *manager = panel.findChild<HostManager *>();
        QVERIFY(manager);
        QSignalSpy requested(&panel, &HostPanel::accessRequested), revoked(&panel, &HostPanel::revokeRequested);
        const QString uuid = "12345678-1111-4222-8333-4444aaaaaaaa";
        const QString other = "87654321-1111-4222-8333-4444bbbbbbbb";
        const auto open = [&](const QJsonArray &raw) {
            auto parsed = HostManager::parseClients({{"status", true}, {"named_certs", raw}});
            for (auto entry : parsed) {
                auto row = entry.toObject();
                if (row["distinct_name"] == true && row["enabled"].isBool())
                    row["access_leaf"] = QString(64, row["uuid"] == uuid ? '1' : '2');
                entry = row;
            }
            emit manager->clients(parsed);
            return panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        };
        const QJsonObject active{{"uuid", uuid}, {"name", "书房"}, {"enabled", true}};
        QJsonObject second{{"uuid", other}, {"name", "背包"}, {"enabled", false}};
        auto *dialog = open({active, second});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        auto *choices = dialog->findChild<QComboBox *>();
        QCOMPARE(choices->currentIndex(), -1);
        QVERIFY(!button(dialog, "暂停所选设备")->isEnabled());
        choices->setCurrentIndex(1);
        QTest::mouseClick(button(dialog, "恢复所选设备"), Qt::LeftButton);
        auto *confirm = dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(confirm && QTest::qWaitForWindowExposed(confirm));
        QVERIFY(button(confirm, "取消")->isDefault() && !button(confirm, "确认恢复")->isDefault());
        QTest::keyClick(confirm, Qt::Key_Return);
        QCOMPARE(requested.count(), 0);
        QTRY_VERIFY(!dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly));
        QCOMPARE(choices->currentData().toString(), other);
        choices->setCurrentIndex(0);
        QTest::mouseClick(button(dialog, "暂停所选设备"), Qt::LeftButton);
        confirm = dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(confirm && QTest::qWaitForWindowExposed(confirm));
        QTest::mouseClick(button(confirm, "确认暂停"), Qt::LeftButton);
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.takeFirst(), QVariantList({uuid, "书房", true, QString(64, '1')}));
        QTRY_VERIFY(!panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly));
        dialog = open({second});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        QTest::mouseClick(button(dialog, "恢复所选设备"), Qt::LeftButton);
        confirm = dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(confirm && QTest::qWaitForWindowExposed(confirm));
        QTest::mouseClick(button(confirm, "确认恢复"), Qt::LeftButton);
        QCOMPARE(requested.takeFirst(), QVariantList({other, "背包", false, QString(64, '2')}));
        QTRY_VERIFY(!panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly));
        second["name"] = "书房";
        dialog = open({active, second});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        choices = dialog->findChild<QComboBox *>();
        choices->setCurrentIndex(0);
        QVERIFY(!button(dialog, "暂停所选设备")->isEnabled());
        choices->setCurrentIndex(1);
        QVERIFY(!button(dialog, "恢复所选设备")->isEnabled());
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!panel.findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly));
        second.remove("enabled");
        dialog = open({second});
        QVERIFY(dialog && QTest::qWaitForWindowExposed(dialog));
        QVERIFY(!button(dialog, "暂停所选设备")->isEnabled());
        QVERIFY(requested.isEmpty() && revoked.isEmpty());
    }
};
int main(int argc,char **argv) {
    QApplication application(argc,argv);
    QTemporaryDir environment;qputenv("XDG_CONFIG_HOME",environment.path().toUtf8());
    if(qEnvironmentVariableIsEmpty("DISPLAY"))qputenv("DISPLAY",":nonexistent");
    HostPanelUiTests tests;return QTest::qExec(&tests,argc,argv);
}
#include "hostpanel-ui-tests.moc"
