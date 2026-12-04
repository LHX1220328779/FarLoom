#include "hostapi.h"
#include "model.h"
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <algorithm>

namespace FarLoom {
namespace {
constexpr qint64 maximumHeader = 16384, maximumBody = 65536;
bool localAddress(const QHostAddress &address) {
    if (address == QHostAddress(QHostAddress::LocalHost)) return true;
    const bool privateRange = address.isInSubnet(QHostAddress("10.0.0.0"),8) ||
        address.isInSubnet(QHostAddress("172.16.0.0"),12) ||
        address.isInSubnet(QHostAddress("192.168.0.0"),16) ||
        address.isInSubnet(QHostAddress("100.64.0.0"),10);
    return privateRange && QNetworkInterface::allAddresses().contains(address);
}
bool safeHeader(const QString &text) {
    for (const QChar c : text) if (c.unicode() < 33 || c.unicode() > 126) return false;
    return text.size() <= 4096;
}
}

HostApi::HostApi(QObject *parent) : QObject(parent) {
    m_timeout.setSingleShot(true);
    m_socket.setReadBufferSize(maximumHeader + maximumBody + 1);
    connect(&m_timeout,&QTimer::timeout,this,[this] { finish({},"本机管理请求超时，请重试。"); });
    connect(&m_socket,&QSslSocket::encrypted,this,[this] {
        if (!m_busy) return;
        if (m_socket.peerCertificate() != m_certificate || !localAddress(m_address) ||
            m_socket.localAddress() != QHostAddress(QHostAddress::LocalHost)) {
            finish({},"本机管理身份或连接来源不符，未发送凭据。"); return;
        }
        m_verified = true;
        if (m_socket.write(m_request) != m_request.size()) finish({},"无法发送本机管理请求。");
        m_request.clear();
    });
    connect(&m_socket,qOverload<const QList<QSslError>&>(&QSslSocket::sslErrors),this,[this](const QList<QSslError> &errors) {
        if (!m_busy || m_socket.peerCertificate() != m_certificate) return;
        for (const auto &error : errors) {
            if (error.error() != QSslError::HostNameMismatch && error.error() != QSslError::SelfSignedCertificate)
                return;
        }
        // The upstream certificate doesn't name the interface's IP. Ignore only
        // these errors for the exact local leaf, never expiry or arbitrary trust.
        m_socket.ignoreSslErrors(errors);
    });
    connect(&m_socket,&QIODevice::readyRead,this,&HostApi::receive);
    connect(&m_socket,&QAbstractSocket::disconnected,this,[this] {
        if (!m_busy) return;
        receive();
        if (m_busy) finish({},"本机管理响应未完整接收。");
    });
    connect(&m_socket,&QAbstractSocket::errorOccurred,this,[this](QAbstractSocket::SocketError error) {
        if (error == QAbstractSocket::RemoteHostClosedError) return;
        if (m_busy) finish({},"无法验证或连接本机管理服务。");
    });
}

void HostApi::configure(const QHostAddress &address,const QSslCertificate &certificate,
                        const QString &username,const QString &password,quint16 port) {
    if (m_busy) throw Error("本机管理请求尚未结束。");
    if (address.protocol() != QAbstractSocket::IPv4Protocol || !localAddress(address) ||
        certificate.isNull() || certificate.isBlacklisted() || !port || username.isEmpty() ||
        username.contains(':') || username.size() > 128 || password.isEmpty() || password.size() > 1024)
        throw Error("本机管理配置不完整或不是本机地址。");
    text(username,512); text(password,2048);
    m_address = address; m_certificate = certificate; m_port = port;
    m_auth = (username + ':' + password).toUtf8().toBase64();
}

void HostApi::request(const QString &method,const QString &path,const QJsonObject &body,
                      const QString &token,bool authenticate,int timeoutMs) {
    send(method,path,body,token,authenticate,timeoutMs,false);
}

void HostApi::probeStartup() {
    send("GET","/api/pin",{},{},true,5000,true);
}

void HostApi::send(const QString &method,const QString &path,const QJsonObject &body,
                   const QString &token,bool authenticate,int timeoutMs,bool startupProbe) {
    if (m_busy) throw Error("已有本机管理请求正在执行。");
    const bool get = method == "GET" && QStringList{"/api/pin","/api/clients/list","/api/csrf-token"}.contains(path);
    const bool post = method == "POST" && QStringList{"/api/pin","/api/password","/api/clients/unpair","/api/clients/update","/api/account/leases"}.contains(path);
    if ((!get && !post) || (!authenticate && !(post && path == "/api/password")) ||
        (get && !body.isEmpty()) || (!token.isEmpty() && !safeHeader(token)) ||
        m_certificate.isNull() || !localAddress(m_address)) throw Error("不支持该本机管理请求。");
    if (post && path != "/api/password" && token.isEmpty()) throw Error("此管理动作需要当前授权令牌。");
    if (path == "/api/clients/update" && (body.size() != 2 || !body["enabled"].isBool() ||
        !QRegularExpression("\\A[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z").match(body["uuid"].toString()).hasMatch()))
        throw Error("设备授权更新参数不完整。");
    const QByteArray payload = post ? QJsonDocument(body).toJson(QJsonDocument::Compact) : QByteArray();
    if (payload.size() > maximumBody) throw Error("本机管理请求过大。");
    m_socket.abort(); m_buffer.clear(); m_headerEnd = -1; m_length = -1; m_verified = false;
    m_startupProbe = startupProbe; m_setupResponse = false;
    m_request = method.toLatin1() + ' ' + path.toLatin1() + " HTTP/1.1\r\nHost: " +
        m_address.toString().toLatin1() + ':' + QByteArray::number(m_port) +
        "\r\nConnection: close\r\nAccept: application/json\r\nContent-Type: application/json\r\n";
    if (authenticate) m_request += "Authorization: Basic " + m_auth + "\r\n";
    if (!token.isEmpty()) m_request += "X-CSRF-Token: " + token.toLatin1() + "\r\n";
    m_request += "Content-Length: " + QByteArray::number(payload.size()) + "\r\n\r\n" + payload;
    auto ssl = QSslConfiguration::defaultConfiguration();
    ssl.setCaCertificates({m_certificate}); ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
    ssl.setProtocol(QSsl::TlsV1_2OrLater); m_socket.setSslConfiguration(ssl);
    m_busy = true;
    if (!m_socket.bind(QHostAddress::LocalHost,0)) { finish({},"无法使用本机回环来源。"); return; }
    m_timeout.start(std::clamp(timeoutMs,1,25000));
    m_socket.connectToHostEncrypted(m_address.toString(),m_port);
}

void HostApi::cancel() { if (m_busy) finish({},"已取消本机管理请求。"); }

void HostApi::receive() {
    if (!m_busy || !m_verified) return;
    m_buffer += m_socket.readAll();
    if (m_buffer.size() > maximumHeader + maximumBody) { finish({},"本机管理响应过大。"); return; }
    if (m_headerEnd < 0) {
        const auto split = m_buffer.indexOf("\r\n\r\n");
        if (split < 0) { if (m_buffer.size() > maximumHeader) finish({},"本机管理响应头过大。"); return; }
        if (split + 4 > maximumHeader) { finish({},"本机管理响应头过大。"); return; }
        auto lines = m_buffer.left(split).split('\n');
        const auto status = QString::fromLatin1(lines.takeFirst().trimmed());
        const bool setup = m_startupProbe && m_address == QHostAddress(QHostAddress::LocalHost) &&
            QRegularExpression("^HTTP/1\\.[01] 307(?: |$)").match(status).hasMatch();
        if (!setup && !QRegularExpression("^HTTP/1\\.[01] 200(?: |$)").match(status).hasMatch()) {
            finish({},"本机管理服务未接受请求，请核对状态后重试。"); return;
        }
        bool lengthFound = false, welcome = false;
        for (auto line : lines) {
            if (line.startsWith(' ') || line.startsWith('\t')) { finish({},"本机管理响应头无效。"); return; }
            if (line.endsWith('\r')) line.chop(1);
            const auto colon = line.indexOf(':');
            if (colon <= 0) { finish({},"本机管理响应头无效。"); return; }
            const auto name = line.left(colon).toLower(); const auto value = line.mid(colon+1).trimmed();
            if (!QRegularExpression("^[!#$%&'*+.^_`|~0-9a-z-]+$").match(QString::fromLatin1(name)).hasMatch()) {
                finish({},"本机管理响应头无效。"); return;
            }
            if (name == "transfer-encoding") { finish({},"本机管理响应格式不支持。"); return; }
            if (setup && name == "location") {
                if (welcome || value != "/welcome") { finish({},"本机管理初始化响应无效。"); return; }
                welcome = true;
            }
            if (name == "content-length") {
                bool ok = false; const auto length = value.toLongLong(&ok);
                if (lengthFound || !ok || length < 0 || length > maximumBody || QByteArray::number(length) != value) {
                    finish({},"本机管理响应长度无效。"); return;
                }
                m_length = length; lengthFound = true;
            }
        }
        if (!lengthFound) { finish({},"本机管理响应缺少长度。"); return; }
        if (setup && (!welcome || m_length != 0)) { finish({},"本机管理初始化响应无效。"); return; }
        m_setupResponse = setup;
        m_headerEnd = split + 4;
    }
    const auto body = m_buffer.mid(m_headerEnd);
    if (body.size() < m_length) return;
    if (body.size() != m_length) { finish({},"本机管理响应包含多余数据。"); return; }
    if (m_setupResponse) { finish({},{},true); return; }
    try { finish(jsonObject(body),{}); }
    catch (const Error &) { finish({},"本机管理响应不是有效对象。"); }
}

void HostApi::finish(const QJsonObject &result,const QString &error,bool needsSetup) {
    if (!m_busy) return;
    m_busy = false; m_timeout.stop(); m_socket.abort();
    m_request.clear(); m_buffer.clear(); m_verified = false;
    if (m_startupProbe) {
        m_startupProbe = false;
        emit startupProbed(needsSetup ? StartupStatus::NeedsSetup :
                          error.isEmpty() ? StartupStatus::Authorized : StartupStatus::Unavailable);
    } else emit completed(result,error);
}
}
