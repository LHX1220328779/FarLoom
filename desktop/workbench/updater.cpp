#include "updater.h"
#include <QCoreApplication>
#include <QDBusInterface>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QStandardPaths>
#include <chrono>

namespace {
constexpr qint64 packageLimit = 512LL * 1024 * 1024;
bool version(const QString &value) {
    return QRegularExpression("^[0-9][A-Za-z0-9.+:~\\-]{0,95}$").match(value).hasMatch();
}
bool https(const QUrl &url) {
    return url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
           url.userInfo().isEmpty() && !url.hasFragment();
}
QProcessEnvironment systemEnvironment() {
    auto env = QProcessEnvironment::systemEnvironment();
    for (const auto *key : {"LD_LIBRARY_PATH", "LD_PRELOAD", "QT_PLUGIN_PATH", "QML2_IMPORT_PATH"}) env.remove(key);
    return env;
}
}

DesktopUpdater::DesktopUpdater(QObject *parent) : QObject(parent) {
    QFile config(QCoreApplication::applicationDirPath() + "/../release.json");
    if (config.open(QIODevice::ReadOnly)) m_release = QJsonDocument::fromJson(config.read(65537)).object();
    m_inspect.setProcessEnvironment(systemEnvironment());
}

DesktopUpdater::~DesktopUpdater() {
    if (m_reply) { m_reply->disconnect(this); m_reply->abort(); }
}

void DesktopUpdater::startAutomaticChecks() {
    if (m_automaticCheck.isActive() || !https(QUrl(m_release["manifestUrl"].toString()))) return;
    using namespace std::chrono_literals;
    connect(&m_automaticCheck, &QTimer::timeout, this, [this] {
        if (m_phase == "idle" || m_phase == "current" || m_phase == "unpublished" ||
            m_phase == "error" || m_phase == "cancelled")
            check();
    });
    m_automaticCheck.start(1h);
    QTimer::singleShot(2s, this, [this] {
        if (m_phase == "idle") check();
    });
}

QJsonObject DesktopUpdater::state() const {
    return {{"phase", m_phase}, {"message", m_message}, {"current", m_release["version"]},
            {"version", m_candidate["version"]}, {"notes", m_candidate["notes"]},
            {"bytes", m_candidate["bytes"]}, {"received", m_received}, {"path", m_path}};
}

void DesktopUpdater::status(const QString &phase, const QString &message) {
    m_phase = phase;
    m_message = message;
    qInfo("FarLoom update: %s", qPrintable(phase));
    emit changed();
}

void DesktopUpdater::fail(const QString &message) {
    if (m_reply) {
        auto *reply = m_reply.data();
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_file.reset();
    status("error", message);
}

QNetworkReply *DesktopUpdater::get(const QUrl &url) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "FarLoom-desktop/" + m_release["version"].toString());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(30000);
    // A package-owned CA is used only by explicitly assembled private update feeds.
    // Normal packages omit it and use the operating system's trusted certificates.
    const auto pem = m_release["caCertificate"].toString().toUtf8();
    if (!pem.isEmpty()) {
        auto ssl = QSslConfiguration::defaultConfiguration();
        ssl.setCaCertificates(QSslCertificate::fromData(pem));
        request.setSslConfiguration(ssl);
    }
    auto *reply = m_network.get(request);
    reply->setReadBufferSize(256 * 1024);
    return reply;
}

void DesktopUpdater::check() {
    if (m_reply || m_inspect.state() != QProcess::NotRunning || installing()) return;
    m_candidate = {};
    m_path.clear();
    m_received = 0;
    const QUrl url(m_release["manifestUrl"].toString());
    if (m_release["package"] != "farloom" || m_release["architecture"] != "amd64" ||
        !version(m_release["version"].toString()) || m_release["channel"].toString().isEmpty() || !https(url)) {
        fail("此构建尚未配置更新源，请使用完整安装包。");
        return;
    }
    status("checking", "正在检查更新…");
    auto data = std::make_shared<QByteArray>();
    m_reply = get(url);
    auto *reply = m_reply.data();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, data] {
        data->append(reply->readAll());
        if (data->size() > 65536) fail("更新信息过大，请稍后重试。");
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data] {
        m_reply = nullptr;
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (code == 404) { status("unpublished", "更新源尚未发布可用版本。"); return; }
        if (reply->error() != QNetworkReply::NoError || code != 200) {
            fail("暂时无法连接更新源，请检查网络后重试。"); return;
        }
        data->append(reply->readAll());
        const auto item = QJsonDocument::fromJson(*data).object();
        const qint64 bytes = item["bytes"].toInteger();
        if (data->size() > 65536 || item["schema"] != 1 || item["package"] != "farloom" ||
            item["architecture"] != m_release["architecture"] || item["channel"] != m_release["channel"] ||
            !version(item["version"].toString()) || !https(QUrl(item["url"].toString())) ||
            !QRegularExpression("^[0-9a-f]{64}$").match(item["sha256"].toString()).hasMatch() ||
            bytes <= 0 || bytes > packageLimit || item["notes"].toString().size() > 8192) {
            fail("更新信息与当前应用不匹配。"); return;
        }
        m_candidate = item;
        m_inspect.disconnect(this);
        connect(&m_inspect, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int exit, QProcess::ExitStatus kind) {
            if (kind != QProcess::NormalExit || exit > 1) { fail("无法比较软件版本。"); return; }
            status(exit == 0 ? "available" : "current", exit == 0 ? "发现新版本" : "当前已是最新版本");
        });
        connect(&m_inspect, &QProcess::errorOccurred, this, [this] { fail("无法读取系统软件包信息。"); });
        m_inspect.start("/usr/bin/dpkg", {"--compare-versions", item["version"].toString(), "gt", m_release["version"].toString()});
    });
}

void DesktopUpdater::download() {
    if (m_phase != "available" || m_reply) return;
    const auto directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) + "/FarLoom";
    if (!QDir().mkpath(directory)) { fail("无法创建下载目录。"); return; }
    m_path = directory + "/farloom_" + m_candidate["version"].toString() + "_amd64.deb";
    m_file = std::make_unique<QSaveFile>(m_path);
    m_file->setDirectWriteFallback(false);
    if (!m_file->open(QIODevice::WriteOnly)) { fail("无法保存更新文件，请检查磁盘空间。"); return; }
    m_hash.reset();
    m_received = 0;
    status("downloading", "正在下载更新…");
    m_reply = get(QUrl(m_candidate["url"].toString()));
    auto *reply = m_reply.data();
    connect(reply, &QNetworkReply::readyRead, this, &DesktopUpdater::readDownload);
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64, qint64) { emit changed(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            fail("下载未完成，请重新检查更新后重试。"); return;
        }
        readDownload();
        if (!m_file) return;
        m_reply = nullptr;
        reply->deleteLater();
        if (m_received != m_candidate["bytes"].toInteger() || m_hash.result().toHex() != m_candidate["sha256"].toString().toLatin1()) {
            fail("更新文件校验失败，未安装。请重新下载。"); return;
        }
        if (!m_file->commit()) { fail("无法保存更新文件，请检查磁盘空间。"); return; }
        m_file.reset();
        inspectPackage();
    });
}

void DesktopUpdater::readDownload() {
    while (m_reply && m_file && m_reply->bytesAvailable()) {
        const auto block = m_reply->read(65536);
        m_received += block.size();
        if (m_received > m_candidate["bytes"].toInteger() || m_file->write(block) != block.size()) {
            fail("下载大小异常或磁盘空间不足。"); return;
        }
        m_hash.addData(block);
    }
}

void DesktopUpdater::inspectPackage() {
    status("verifying", "正在核对安装包…");
    m_inspect.disconnect(this);
    connect(&m_inspect, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exit, QProcess::ExitStatus kind) {
        const auto output = m_inspect.readAllStandardOutput();
        const auto expected = QString("Package: farloom\nVersion: %1\nArchitecture: amd64\n").arg(m_candidate["version"].toString()).toUtf8();
        if (exit != 0 || kind != QProcess::NormalExit || output != expected) {
            QFile::remove(m_path);
            fail("安装包名称、版本或架构不匹配，未安装。"); return;
        }
        status("ready", "下载完成，可安装更新。配对与设置将保留。");
    });
    connect(&m_inspect, &QProcess::errorOccurred, this, [this] { fail("无法核对安装包，请重新检查更新。"); });
    m_inspect.start("/usr/bin/dpkg-deb", {"--field", m_path, "Package", "Version", "Architecture"});
}

void DesktopUpdater::cancel() {
    if (m_phase != "checking" && m_phase != "downloading") return;
    if (m_reply) {
        auto *reply = m_reply.data();
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_inspect.disconnect(this);
    if (m_inspect.state() != QProcess::NotRunning) m_inspect.kill();
    m_file.reset();
    status("cancelled", "已取消，可重新检查更新。");
}

void DesktopUpdater::install() {
    if (m_phase != "ready") return;
    // Recheck the saved bytes at the handoff boundary; never execute a shell or run the app as root.
    QFile file(m_path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || file.size() != m_candidate["bytes"].toInteger() ||
        !hash.addData(&file) || hash.result().toHex() != m_candidate["sha256"].toString().toLatin1()) {
        fail("下载文件已改变，请重新下载。"); return;
    }
    status("installing", "正在请求系统安装授权…");
    QDBusInterface manager("org.freedesktop.PackageKit", "/org/freedesktop/PackageKit", "org.freedesktop.PackageKit", QDBusConnection::systemBus());
    auto *pending = new QDBusPendingCallWatcher(manager.asyncCall("CreateTransaction"), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
        QDBusPendingReply<QDBusObjectPath> result = *call;
        call->deleteLater();
        if (result.isError()) { status("ready", "无法打开系统安装服务。安装包已保存在下载目录，可稍后重试。"); return; }
        m_transaction = result.value().path();
        auto bus = QDBusConnection::systemBus();
        bus.connect("org.freedesktop.PackageKit", m_transaction, "org.freedesktop.PackageKit.Transaction", "ErrorCode", this, SLOT(installError(uint,QString)));
        bus.connect("org.freedesktop.PackageKit", m_transaction, "org.freedesktop.PackageKit.Transaction", "Finished", this, SLOT(installFinished(uint,uint)));
        QDBusInterface transaction("org.freedesktop.PackageKit", m_transaction, "org.freedesktop.PackageKit.Transaction", bus);
        transaction.call("SetHints", QStringList{"interactive=true"});
        auto *installing = new QDBusPendingCallWatcher(transaction.asyncCall("InstallFiles", QVariant::fromValue<qulonglong>(0), QStringList{m_path}), this);
        connect(installing, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
            QDBusPendingReply<> result = *call;
            call->deleteLater();
            if (result.isError()) status("ready", "安装未获授权或服务不可用。安装包已保留，可重试。");
        });
    });
}

void DesktopUpdater::installError(uint code, const QString &details) {
    Q_UNUSED(code);
    Q_UNUSED(details);
    m_message = "系统未完成安装，请确认安装授权、网络及软件包管理器状态后重试。";
    emit changed();
}

void DesktopUpdater::installFinished(uint exit, uint seconds) {
    Q_UNUSED(seconds);
    auto bus = QDBusConnection::systemBus();
    bus.disconnect("org.freedesktop.PackageKit", m_transaction, "org.freedesktop.PackageKit.Transaction", {}, this, nullptr);
    m_transaction.clear();
    status(exit == 1 ? "installed" : "ready", exit == 1 ? "更新已安装，关闭并重新打开远岚即可使用。" : "安装未完成，安装包已保留，可重试。");
}
