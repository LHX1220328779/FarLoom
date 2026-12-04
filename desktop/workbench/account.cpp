#include "account.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSslConfiguration>
#include <QStandardPaths>
#include <QUuid>
#include <openssl/pem.h>
#include <openssl/rsa.h>

namespace {
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
QJsonObject readObject(const QString &name) {
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 32768) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}
QByteArray bytes(BIO *bio) {
    char *p = nullptr; const auto n = BIO_get_mem_data(bio, &p);
    return n > 0 ? QByteArray(p, n) : QByteArray();
}
bool opaque(const QString &s) { return QRegularExpression("^[A-Za-z0-9_-]{43}$").match(s).hasMatch(); }
QString nativeSettings(const QString &root) { return root + "/Moonlight Game Streaming Project/Moonlight.conf"; }
bool validQuality(const QJsonObject &draft) {
    const QMap<int,int> heights{{1280,720},{1920,1080},{2560,1440},{3840,2160}};
    const int width = draft["width"].toInt();
    const bool hasAuto = draft.contains("autoBitrate");
    const bool hasFloor = draft.contains("autoBitrateFloorKbps");
    const int rate = draft["bitrateKbps"].toInt();
    const bool valid = draft.size() == 5 + hasAuto + hasFloor && (!hasAuto || draft["autoBitrate"].isBool()) &&
        heights.contains(width) && heights.value(width) == draft["height"].toInt() &&
        QList<int>{30,60,90,120}.contains(draft["fps"].toInt()) &&
        QList<int>{4000,6000,10000,15000,20000,30000,40000,60000,80000}.contains(rate) &&
        draft["hostAudio"].isBool();
    if (!valid) return false;
    try {
        FarLoom::Settings::parseAutoBitrateFloor(draft["autoBitrateFloorKbps"], rate);
        return true;
    } catch (const FarLoom::Error &) {
        return false;
    }
}
QSettings assistanceSettings() {
    return QSettings(QSettings::IniFormat, QSettings::UserScope, "farloom", "workbench-assistance");
}
}

DesktopAccount::DesktopAccount(FarLoom::HostManager &h, StudioSession &s, bool demo) : host(h), session(s) {
    if (demo) return;
    const auto cfg = readObject(qEnvironmentVariable("FARLOOM_ACCOUNT_CONFIG", "/etc/farloom/account.json"));
    const auto url = QUrl(cfg["origin"].toString(), QUrl::StrictMode);
    if (url.scheme() != "https" || !url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (!url.path().isEmpty() && url.path() != "/") || url.hasQuery() || url.hasFragment()) return;
    origin = url; ca = cfg["caCertificate"].toString().toUtf8();
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/farloom";
    QDir().mkpath(dir);
    path = dir + "/account-" + QCryptographicHash::hash(origin.toEncoded(), QCryptographicHash::Sha256).toHex() + ".json";
    const auto saved = readObject(path);
    id = saved["id"].toString(); credential = saved["credential"].toString(); token = saved["session"].toString();
    access = saved["access"].toBool(true);
    profiles = saved["profiles"].toObject();
    const auto preferences = QJsonDocument::fromJson(assistanceSettings().value("quality").toByteArray()).object();
    if (validQuality(preferences)) assistanceQuality = preferences;
    connect(&timer, &QTimer::timeout, this, &DesktopAccount::tick);
    connect(&host, &FarLoom::HostManager::changed, this, [this] {
        const bool available = host.ready();
        if (hosted != available) { hosted = available; nextPresence = 0; }
    });
    connect(&session, &StudioSession::accountFinished, this, [this] {
        if (session.failed() && error.isEmpty()) error = session.detail();
        endGrant();
    });
    timer.start(1000);
    if (!token.isEmpty()) QTimer::singleShot(0, this, &DesktopAccount::tick);
}
bool DesktopAccount::save() {
    QSaveFile file(path);
    const auto data = QJsonDocument(QJsonObject{{"id",id},{"credential",credential},{"session",token},{"access",access},{"profiles",profiles}}).toJson();
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner) &&
        file.write(data) == data.size() && file.commit();
}
QJsonObject DesktopAccount::state() const {
    QJsonObject state{{"configured",!origin.isEmpty()}, {"id",id}, {"signed",!token.isEmpty()}, {"qr",qr},
        {"working",busyAction || signing}, {"connecting",watching}, {"target",target}, {"access",access}, {"fresh",fresh},
        {"devices",devices}, {"profiles",profiles}, {"permanent",permanent}, {"code",code}, {"error",error},{"completed",completed},{"revision",revision}};
    if (!assistanceQuality.isEmpty()) state["assistanceQuality"] = assistanceQuality;
    return state;
}
void DesktopAccount::post(const QString &route, const QJsonObject &body, Result done) {
    auto url = origin; url.setPath("/v1/" + route);
    QNetworkRequest req(url); req.setTransferTimeout(6000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    if (!credential.isEmpty()) req.setRawHeader("Authorization","Bearer " + credential.toLatin1());
    if (!token.isEmpty()) req.setRawHeader("X-Account-Session", token.toLatin1());
    if (!ca.isEmpty()) {
        auto tls = req.sslConfiguration();
        tls.setCaCertificates(QSslCertificate::fromData(ca));
        req.setSslConfiguration(tls);
    }
    auto *reply = net.post(req,QJsonDocument(body).toJson(QJsonDocument::Compact));
    reply->setReadBufferSize(262145);
    auto *deadline = new QTimer(reply); deadline->setSingleShot(true);
    connect(deadline,&QTimer::timeout,reply,&QNetworkReply::abort); deadline->start(7000);
    connect(reply,&QNetworkReply::finished,this,[this,reply,done=std::move(done)] {
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data = QJsonDocument::fromJson(reply->read(262145)); reply->deleteLater();
        done(code == 200 && !data.isObject() ? 0 : code,data.object()); emit changed();
    });
}
void DesktopAccount::registerDevice(std::function<void(const QString &)> done) {
    busyAction = true;
    post("register",{{"name",QHostInfo::localHostName().left(64)}},[this,done=std::move(done)](int status,const auto &v) {
        busyAction = false;
        if (status != 200 || !opaque(v["credential"].toString())) { done("无法联系账号服务"); return; }
        const auto previousId = id, previousCredential = credential;
        id = v["id"].toString(); credential = v["credential"].toString();
        if (!save()) { id = previousId; credential = previousCredential; done("无法保存本机设备号"); return; }
        done({});
    });
}
void DesktopAccount::clearLogin() {
    ++scan; const auto previous = poll;
    poll.clear(); qr.clear(); signing = false;
    if (!previous.isEmpty()) post("login/cancel",{{"poll",previous}},[](int,const auto &){});
}
void DesktopAccount::clearCode() { code.clear(); codeGeneration.clear(); codeUntil = 0; }
void DesktopAccount::resetAccount() {
    ++generation; clearLogin(); endGrant();
    token.clear(); clearCode(); devices = {}; applied = {}; permanent = fresh = false; access = true;
    if (host.ready()) host.setAccountLeases({},[](bool){});
    save(); emit changed();
}
void DesktopAccount::endGrant() {
    ++connection; const auto old = grant;
    watching = false; grantPoll = false; grant.clear(); target.clear(); connectionQuality = {};
    connectionWithCode = false;
    if (!old.isEmpty()) post("disconnect",{{"grant",old}},[](int,const auto &){});
    if (session.accountSession()) session.cancel();
    else { profile.reset(); pem.clear(); }
    emit changed();
}
void DesktopAccount::tick() {
    if (!code.isEmpty() && now() >= codeUntil) { clearCode(); emit changed(); }
    if (!poll.isEmpty() && now() >= loginUntil) { clearLogin(); error = "二维码已过期"; emit changed(); }
    if (!poll.isEmpty() && !signing) {
        signing = true;
        post("login/poll",{{"poll",poll}},[this,g=scan](int status,const auto &v) {
            if (g != scan) return;
            signing = false;
            if (status == 200 && opaque(v["session"].toString())) {
                token = v["session"].toString(); ++generation; poll.clear(); qr.clear(); error.clear(); access = true;
                if (!save()) { post("logout",{},[](int,const auto &){}); resetAccount(); error="无法保存本机登录状态"; return; }
                nextPresence = 0; presence();
            } else if (status == 403 || status == 410) { clearLogin(); error = v["error"].toString(); }
        });
    }
    if (!token.isEmpty() && now() >= nextPresence) presence();
    if (watching && !grant.isEmpty() && !grantPoll) pollGrant();
}
void DesktopAccount::presence() {
    if (pulse || applying || token.isEmpty()) return;
    pulse = true; nextPresence = now() + 4000;
    const auto descriptor = access ? host.accountHost() : QJsonObject{};
    post("presence",{{"host",descriptor.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(descriptor)},{"applied",applied}},
         [this,g=generation,descriptor,observedCode=codeGeneration](int status,const auto &v) {
        pulse = false;
        if (g != generation) return;
        if (status == 401) { resetAccount(); error = "微信登录已失效"; return; }
        if (status != 200) { fresh = false; return; }
        fresh = true; devices = v["devices"].toArray(); permanent = v["permanent"].toBool();
        if (!observedCode.isEmpty() && observedCode == codeGeneration) {
            const auto temporary = v["temporaryCode"];
            const auto reported = temporary.toObject()["generation"].toString();
            if (temporary.isNull() || (!QUuid(reported).isNull() && reported != observedCode)) clearCode();
        }
        QJsonArray ids, certs;
        if (access && !descriptor.isEmpty() && descriptor == host.accountHost()) {
            for (const auto entry : v["grants"].toArray()) {
                const auto row = entry.toObject();
                if (!opaque(row["id"].toString()) || row["pem"].toString().isEmpty() || certs.size() >= 8) return;
                certs.append(row["pem"]); ids.append(row["id"]);
            }
        }
        if (!host.ready() || (ids.isEmpty() && applied.isEmpty())) { applied = {}; return; }
        applying = true;
        host.setAccountLeases(certs,[this,g,ids](bool ok) {
            applying = false;
            if (generation != g) { if (host.ready()) host.setAccountLeases({},[](bool){}); return; }
            const auto previous = applied; applied = ok ? ids : QJsonArray{};
            if (ok && previous != applied) { nextPresence = 0; QTimer::singleShot(0,this,&DesktopAccount::presence); }
        });
    });
}
bool DesktopAccount::prepareKey() {
    auto dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty()) return false;
    profile = std::make_unique<QTemporaryDir>(dir + "/farloom-session-XXXXXX");
    if (!profile->isValid()) return false;
    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key(EVP_RSA_gen(2048),EVP_PKEY_free);
    std::unique_ptr<X509,decltype(&X509_free)> leaf(X509_new(),X509_free);
    std::unique_ptr<BIO,decltype(&BIO_free)> publicBio(BIO_new(BIO_s_mem()),BIO_free), privateBio(BIO_new(BIO_s_mem()),BIO_free);
    if (!key || !leaf || !publicBio || !privateBio) return false;
    auto *name = X509_get_subject_name(leaf.get());
    if (!X509_set_version(leaf.get(),2) || !ASN1_INTEGER_set(X509_get_serialNumber(leaf.get()),1) ||
        !X509_gmtime_adj(X509_getm_notBefore(leaf.get()),-300) || !X509_gmtime_adj(X509_getm_notAfter(leaf.get()),86400) ||
        !X509_NAME_add_entry_by_txt(name,"CN",MBSTRING_ASC,reinterpret_cast<const unsigned char *>("FarLoom Session"),-1,-1,0) ||
        !X509_set_issuer_name(leaf.get(),name) || !X509_set_pubkey(leaf.get(),key.get()) ||
        !X509_sign(leaf.get(),key.get(),EVP_sha256()) || !PEM_write_bio_X509(publicBio.get(),leaf.get()) ||
        !PEM_write_bio_PrivateKey(privateBio.get(),key.get(),nullptr,nullptr,0,nullptr,nullptr)) return false;
    pem = bytes(publicBio.get());
    QSettings settings(nativeSettings(profile->path()),QSettings::NativeFormat);
    settings.setValue("key",bytes(privateBio.get())); settings.setValue("certificate",pem);
    settings.setValue("uniqueid",QUuid::createUuid().toRfc4122().toHex().left(16)); settings.sync();
    return settings.status() == QSettings::NoError;
}
bool DesktopAccount::startViewer(const QJsonObject &remote) {
    if (!profile || QUuid(remote["uuid"].toString()).isNull() || remote["address"].toString().isEmpty()) return false;
    const QSslCertificate pin(remote["pem"].toString().toLatin1());
    if (pin.isNull()) return false;
    QSettings settings(nativeSettings(profile->path()),QSettings::NativeFormat);
    settings.beginWriteArray("hosts",1); settings.setArrayIndex(0);
    settings.setValue("hostname",remote["name"].toString()); settings.setValue("uuid",remote["uuid"].toString());
    settings.setValue("srvcert",pin.toPem()); settings.setValue("manualaddress",remote["address"].toString());
    settings.endArray(); settings.sync();
    return settings.status() == QSettings::NoError && session.connectAccount(remote,profile->path(),connectionQuality,connectionWithCode);
}
bool DesktopAccount::connectDevice(const QJsonObject &packet) {
    const auto password = packet["password"];
    if (session.busy() || watching || (token.isEmpty() && password.isUndefined())) return false;
    target = packet["target"].toString();
    connectionWithCode = !password.isUndefined();
    connectionQuality = connectionWithCode && !assistanceQuality.isEmpty() ? assistanceQuality : profiles[target].toObject();
    watching = true;
    const int attempt = ++connection;
    if (!opaque(credential) && !password.isUndefined()) {
        registerDevice([this,attempt,password](const QString &failure) {
            if (attempt != connection) return;
            if (!failure.isEmpty()) { endGrant(); error = failure; return; }
            requestGrant(password);
        });
        return true;
    }
    return requestGrant(password);
}
bool DesktopAccount::requestGrant(const QJsonValue &password) {
    if (session.busy() || !prepareKey()) {
        const auto failure = session.busy() ? "正在处理另一项远控操作" : "无法建立本次连接身份";
        endGrant(); error = failure; return false;
    }
    QJsonObject body{{"target",target},{"pem",QString::fromLatin1(pem)}};
    if (!password.isUndefined()) body["password"] = password;
    post("connect",body,[this,attempt=connection](int status,const auto &v) {
        if (attempt != connection) {
            if (opaque(v["grant"].toString())) post("disconnect",{{"grant",v["grant"]}},[](int,const auto &){});
            return;
        }
        if (status != 200 || !opaque(v["grant"].toString())) { endGrant(); error = v["error"].toString("未能申请连接"); return; }
        grant = v["grant"].toString(); grantUntil = now() + 20000; pollGrant();
    });
    return true;
}
void DesktopAccount::pollGrant() {
    if (now() >= grantUntil) { endGrant(); error = "连接授权已过期"; return; }
    grantPoll = true;
    post("grant",{{"grant",grant}},[this,c=connection](int status,const auto &v) {
        if (c != connection) return;
        grantPoll = false;
        if (!status || status >= 500) return;
        if (status != 200) { endGrant(); error = "连接授权已失效"; return; }
        if (v["host"].isObject()) {
            grantUntil = now() + 23000;
            if (!session.accountSession() && !startViewer(v["host"].toObject())) { endGrant(); error = "未能打开远程桌面"; }
        }
    });
}
bool DesktopAccount::dispatch(const QString &action,const QJsonObject &p) {
    if (action == "account.cancelLogin") { clearLogin(); return true; }
    if (action == "account.disconnect") { endGrant(); return true; }
    if (origin.isEmpty()) { error = "微信登录服务尚未配置"; return false; }
    if (action == "account.refresh") { nextPresence = 0; tick(); return true; }
    if (busyAction) return false;
    error.clear();
    if (action == "account.connect") return connectDevice(p);
    if (action == "account.assistQuality") {
        const auto draft = p["draft"].toObject();
        if (session.busy() || watching || !validQuality(draft)) return false;
        auto settings = assistanceSettings();
        settings.setValue("quality", QJsonDocument(draft).toJson(QJsonDocument::Compact));
        settings.sync();
        if (settings.status() != QSettings::NoError) { error = "无法保存协助画质"; return false; }
        assistanceQuality = draft;
        return true;
    }
    if (action == "account.login" && !opaque(credential)) {
        registerDevice([this,attempt=scan](const QString &failure) {
            if (attempt != scan) return;
            if (!failure.isEmpty()) { error = failure; return; }
            dispatch("account.login",{});
        });
        return true;
    }
    if (action == "account.login" && token.isEmpty()) {
        clearLogin();
        auto login = [this,g=scan] {
            busyAction = true;
            post("login",{},[this,g](int status,const auto &v) {
                busyAction = false;
                if (g != scan) return;
                const QUrl url(v["url"].toString());
                if (status != 200 || url.scheme() != "https" || url.authority() != "open.weixin.qq.com" ||
                    url.path() != "/connect/qrconnect" || !opaque(v["poll"].toString())) { error = "未能获取微信二维码"; return; }
                qr = url.toString(QUrl::FullyEncoded); poll = v["poll"].toString(); loginUntil = now() + 180000;
            });
        };
        login();
        return true;
    }
    if (token.isEmpty()) return false;
    if (action == "account.quality") {
        const auto key = p["target"].toString();
        const auto q = p["draft"].toObject();
        bool owned = false;
        for (const auto entry : devices) if (entry.toObject()["id"] == key && entry.toObject()["self"] == false) owned=true;
        if (!owned || watching || !validQuality(q)) return false;
        const auto previous=profiles;
        profiles[key]=q;
        if (!save()) { profiles=previous;return false; }
        return true;
    }
    if (action == "account.access" && p["value"].isBool()) {
        access = p["value"].toBool(); ++generation; applied = {};
        if (!access && host.ready()) host.setAccountLeases({},[](bool){});
        save(); nextPresence = 0; presence(); return true;
    }
    const QString route = action.mid(8);
    if (!QStringList{"logout","forget","password","code"}.contains(route)) return false;
    if (route == "logout" && watching) endGrant();
    busyAction = true;
    QJsonObject body;
    if (route == "forget") body["target"] = p["target"];
    if (route == "password") body["password"] = p["password"];
    post(route,body,[this,route,g=generation](int status,const auto &v) {
        busyAction = false;
        if (generation != g) return;
        if (status != 200) { error = v["error"].toString("暂时无法完成此操作"); return; }
        completed = route; ++revision;
        if (route == "logout") { resetAccount(); return; }
        if (route == "code") {
            code = v["code"].toString(); codeGeneration = v["generation"].toString();
            codeUntil = now() + v["seconds"].toInt() * 1000LL;
        }
        nextPresence = 0; presence();
    });
    return true;
}
