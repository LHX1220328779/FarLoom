#include "hostmanager.h"
#include "model.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTcpServer>
#include <QTemporaryDir>
#include <fcntl.h>
#include <memory>
#include <openssl/pem.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FarLoom {
namespace {
void require(bool value, const char *message) {
    if (!value)
        throw Error(QString::fromUtf8(message));
}
bool regularPrivate(const QString &path, bool missing = false, bool publicCertificate = false) {
    struct stat status{};
    if (::lstat(QFile::encodeName(path), &status) < 0)
        return missing && errno == ENOENT;
    return S_ISREG(status.st_mode) && status.st_uid == getuid() && status.st_nlink == 1 &&
           !(status.st_mode & (publicCertificate ? 0033 : 0077));
}
QByteArray readBounded(const QString &path, int limit = 1024 * 1024, bool publicCertificate = false) {
    require(regularPrivate(path, false, publicCertificate), "本机配置权限或文件类型异常，未读取或覆盖");
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "无法读取本机配置");
    const auto bytes = file.read(limit + 1);
    require(bytes.size() <= limit, "本机配置过大");
    return bytes;
}
void writePrivate(const QString &path, const QByteArray &bytes) {
    require(!QFileInfo(path).isSymLink(), "本机配置不允许符号链接");
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner),
            "无法创建本机私有配置");
    require(file.write(bytes) == bytes.size() && file.flush() && ::fsync(file.handle()) == 0 && file.commit(),
            "本机配置保存失败");
}
bool privateIp(const QHostAddress &ip) {
    return ip.protocol() == QAbstractSocket::IPv4Protocol &&
           (ip.isInSubnet(QHostAddress("10.0.0.0"), 8) || ip.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
            ip.isInSubnet(QHostAddress("192.168.0.0"), 16));
}
QString safeName(const QJsonValue &value) {
    QString name = value.toString();
    name.replace(QRegularExpression("[\\p{C}]"), " ");
    name = name.left(128).simplified().normalized(QString::NormalizationForm_C);
    return name.isEmpty() ? QStringLiteral("未命名设备") : name;
}
} // namespace

QVector<HostOutput> HostManager::parseOutputs(const QByteArray &raw) {
    require(raw.size() <= 128 * 1024, "显示器信息过大");
    const QRegularExpression pattern("^([A-Za-z][A-Za-z0-9_.:-]{0,79}) connected (primary "
                                     ")?[1-9][0-9]{0,4}x[1-9][0-9]{0,4}[+-]-?[0-9]+[+-]-?[0-9]+(?:\\s|$)");
    QVector<HostOutput> result;
    for (const auto &line : QString::fromUtf8(raw).split('\n')) {
        const auto match = pattern.match(line);
        if (match.hasMatch())
            result.append({match.captured(1), !match.captured(2).isEmpty()});
    }
    return result;
}
HostInterface HostManager::selectInterface(const QVector<HostInterface> &available,
                                           const QByteArray &routes) {
    QVector<HostInterface> choices;
    for (const auto &entry : available) {
        if (QRegularExpression("^(lo|tailscale|docker|veth|br-|virbr|tun|tap)").match(entry.name).hasMatch())
            continue;
        if (privateIp(QHostAddress(entry.address)))
            choices.append(entry);
    }
    require(!choices.isEmpty(), "尚未连接可用局域网，请连接 Wi-Fi 或网线后重试");
    const auto document = QJsonDocument::fromJson(routes);
    require(document.isArray(), "无法核实本机默认路由");
    for (const auto &route : document.array())
        for (const auto &entry : choices)
            if (route.toObject()["dev"] == entry.name)
                return entry;
    return choices.first();
}
QString HostManager::configuredOutput(const QByteArray &config) {
    const QRegularExpression pattern("^[ \\t]*output_name[ \\t]*=([^\\r\\n]*)",
                                     QRegularExpression::MultilineOption);
    auto matches = pattern.globalMatch(QString::fromUtf8(config));
    require(matches.hasNext(), "既有配置没有明确采集屏幕，未改为其他屏幕");
    const auto output = matches.next().captured(1).trimmed();
    require(!matches.hasNext() &&
                QRegularExpression("^[A-Za-z][A-Za-z0-9_.:-]{0,79}$").match(output).hasMatch(),
            "既有采集屏幕配置无效");
    return output;
}
QJsonObject HostManager::identity(const QString &profile) {
    const auto path = profile + "/local-identity.json";
    if (!QFileInfo::exists(path) && !QFileInfo(path).isSymLink()) {
        const auto state = profile + "/sunshine/sunshine_state.json";
        if (QFileInfo::exists(state)) {
            const auto record = jsonObject(readBounded(state));
            require(record["username"].toString().isEmpty() && record["password"].toString().isEmpty(),
                    "检测到手动管理身份，未覆盖现有配对配置");
        }
        QByteArray random(48, Qt::Uninitialized);
        for (int i = 0; i < random.size(); ++i)
            random[i] = char(QRandomGenerator::system()->generate() & 255);
        const QJsonObject record{
            {"version", 1},
            {"username", "farloom-local"},
            {"password", QString::fromLatin1(random.toBase64(QByteArray::Base64UrlEncoding |
                                                             QByteArray::OmitTrailingEquals))}};
        const int fd =
            ::open(QFile::encodeName(path), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        require(fd >= 0, "无法创建本机身份，未替换原身份");
        QFile file;
        file.open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle);
        const auto bytes = QJsonDocument(record).toJson();
        require(file.write(bytes) == bytes.size() && file.flush() && ::fsync(fd) == 0, "本机身份写入失败");
    }
    const auto record = jsonObject(readBounded(path, 16384));
    require(record["version"].isDouble() && record["version"].toDouble() == 1 &&
                record["username"] == "farloom-local" && record["password"].isString() &&
                record["password"].toString().size() >= 48,
            "本机身份损坏，未重置配对");
    return record;
}
QJsonArray HostManager::parsePairings(const QJsonObject &record) {
    require(record["pairings"].isArray() && record["pairings"].toArray().size() <= 256, "待配对列表格式无效");
    QJsonArray result;
    QSet<QString> ids;
    QSet<QString> names, duplicateNames;
    for (const auto &value : record["pairings"].toArray()) {
        const auto row = value.toObject();
        require(QRegularExpression("^[a-fA-F0-9]{32}$").match(row["id"].toString()).hasMatch() &&
                    row["name"].isString() && !row["name"].toString().isEmpty() &&
                    row["name"].toString().toUtf8().size() <= 128,
                "配对请求身份无效");
        const auto id = row["id"].toString().toLower();
        require(!ids.contains(id), "重复的待配对请求身份");
        ids.insert(id);
        const auto displayName = safeName(row["name"]);
        const auto key = displayName.toCaseFolded();
        if (names.contains(key))
            duplicateNames.insert(key);
        names.insert(key);
        result.append(
            QJsonObject{{"id", row["id"]}, {"name", row["name"]}, {"display_name", displayName}});
    }
    for (auto entry : result) {
        auto row = entry.toObject();
        row["ambiguous_name"] = duplicateNames.contains(row["display_name"].toString().toCaseFolded());
        entry = row;
    }
    return result;
}
QJsonArray HostManager::parseClients(const QJsonObject &record) {
    require(record["named_certs"].isArray() && record["named_certs"].toArray().size() <= 4096,
            "已配对列表格式无效");
    QJsonArray result;
    QSet<QString> ids;
    QHash<QString, int> nameCounts;
    static const QRegularExpression fullUuid("\\A[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z");
    for (const auto &value : record["named_certs"].toArray()) {
        const auto row = value.toObject();
        require(QRegularExpression("^[a-fA-F0-9-]{32,36}$").match(row["uuid"].toString()).hasMatch(),
                "配对设备身份无效");
        const auto id = row["uuid"].toString().toLower();
        require(!ids.contains(id), "重复的已配对设备身份");
        ids.insert(id);
        const auto name = safeName(row["name"]);
        ++nameCounts[name.toCaseFolded()];
        QJsonObject device{{"uuid", row["uuid"]}, {"name", name}};
        const auto raw = row["name"].toString();
        if (record["status"] == true && row["enabled"].isBool() && !raw.isEmpty() && raw == name && raw.toUtf8().size() <= 128 &&
            fullUuid.match(row["uuid"].toString()).hasMatch()) {
            device["enabled"] = row["enabled"];
            device["source_name"] = raw;
        }
        result.append(device);
    }
    for (auto entry : result) {
        auto device = entry.toObject();
        device["distinct_name"] = nameCounts.value(device["name"].toString().toCaseFolded()) == 1;
        entry = device;
    }
    return result;
}
QJsonArray HostManager::bindClientCertificates(QJsonArray rows, const QJsonObject &state) {
    const auto root = state["root"].toObject();
    const auto legacy = root["devices"];
    const auto stored = root["named_devices"];
    if (!(legacy.isUndefined() || legacy == "" || (legacy.isArray() && legacy.toArray().isEmpty())) ||
        !stored.isArray() || stored.toArray().size() != rows.size() || rows.size() > 128) return rows;
    QHash<QString, QString> leaves, names;
    QHash<QString, int> counts;
    for (const auto &entry : stored.toArray()) {
        const auto record = entry.toObject();
        const auto id = record["uuid"].toString();
        const auto pem = record["cert"].toString().toLatin1();
        if (id.isEmpty() || leaves.contains(id) || !record["name"].isString() || pem.isEmpty() || pem.size() > 16384) return rows;
        const auto certificates = QSslCertificate::fromData(pem, QSsl::Pem);
        if (certificates.size() != 1 || certificates.first().isNull() ||
            QByteArray(pem).replace("\r\n", "\n").trimmed() != certificates.first().toPem().trimmed()) return rows;
        const QString digest = QString::fromLatin1(certificates.first().digest(QCryptographicHash::Sha256).toHex());
        leaves.insert(id, digest); names.insert(id, record["name"].toString()); ++counts[digest];
    }
    for (const auto &entry : rows) {
        const auto row = entry.toObject();
        if (!leaves.contains(row["uuid"].toString())) return rows;
    }
    for (auto entry : rows) {
        auto row = entry.toObject();
        const auto id = row["uuid"].toString(), digest = leaves.value(id);
        if (row["enabled"].isBool() && row["distinct_name"] == true && names.value(id) == row["source_name"].toString() && counts.value(digest) == 1)
            row["access_leaf"] = digest;
        entry = row;
    }
    return rows;
}
QJsonObject HostManager::clientBindingState(const QString &profile) {
    const auto clean = QDir::cleanPath(profile);
    require(QDir::isAbsolutePath(clean) && clean == profile, "无法核对本机授权目录");
    struct Handle {
        int fd;
        ~Handle() { if (fd >= 0) ::close(fd); }
    };
    const int folderFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    Handle owner{::open("/", folderFlags)};
    for (const auto &name : clean.split('/', Qt::SkipEmptyParts)) {
        const int next = ::openat(owner.fd, QFile::encodeName(name), folderFlags);
        require(next >= 0, "无法核对本机授权目录");
        ::close(owner.fd);
        owner.fd = next;
    }
    struct stat info{};
    const auto privateFolder = [&](int fd) {
        return fd >= 0 && ::fstat(fd, &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == getuid() && !(info.st_mode & 0077);
    };
    require(privateFolder(owner.fd), "本机授权目录不是用户私有目录");
    const Handle engine{::openat(owner.fd, "sunshine", folderFlags)};
    require(privateFolder(engine.fd), "主机授权目录不是用户私有目录");
    const Handle state{::openat(engine.fd, "sunshine_state.json", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)};
    constexpr int limit = 1024 * 1024;
    require(state.fd >= 0 && ::fstat(state.fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == getuid() &&
            info.st_nlink == 1 && !(info.st_mode & 0077) && info.st_size > 0 && info.st_size <= limit, "无法核对私有授权文件");
    QFile file;
    require(file.open(state.fd, QIODevice::ReadOnly), "无法读取授权记录");
    const auto data = file.read(limit + 1);
    require(data.size() <= limit && file.error() == QFileDevice::NoError, "无法核对完整授权记录");
    return jsonObject(data);
}
QJsonArray HostManager::localClients(const QJsonObject &record) const {
    const auto rows = parseClients(record);
    if (!rows.isEmpty()) {
        try {
            return bindClientCertificates(rows, clientBindingState(m_profile));
        } catch (const Error &) {}
    }
    return rows;
}
bool HostManager::matchesClientAccess(const QJsonArray &rows, const QString &uuid, const QString &name, bool enabled, const QString &leaf) {
    for (const auto &entry : rows) {
        const auto row = entry.toObject();
        if (leaf.size() == 64 && row["access_leaf"] == leaf && row["uuid"] == uuid && row["source_name"] == name &&
            row["distinct_name"] == true && row["enabled"] == QJsonValue(enabled))
            return true;
    }
    return false;
}

HostManager::HostManager(QString profile, QString runtime, QObject *parent)
    : QObject(parent), m_profile(std::move(profile)), m_runtime(std::move(runtime)), m_api(this),
      m_advertisement(this) {
    connect(&m_advertisement, &Advertisement::ready, this, [this] {
        if (m_preparing && !m_stopping)
            becameReady();
    });
    connect(&m_advertisement, &Advertisement::error, this, [this](const QString &) {
        if (!active() || m_stopping) return;
        if (m_preparing) becameReady();
        if (m_ready) emit notice("附近发现不可用，可通过地址连接。", false);
    });
    m_commandTimeout.setSingleShot(true);
    m_probeTimer.setSingleShot(true);
    connect(&m_commandTimeout, &QTimer::timeout, this, [this] {
        m_commandCallback = {};
        m_command.kill();
        fail("本机环境检查超时");
    });
    connect(&m_command, &QProcess::readyReadStandardOutput, this, [this] {
        m_commandOutput += m_command.readAllStandardOutput();
        if (m_commandOutput.size() > 128 * 1024) {
            m_commandCallback = {};
            m_command.kill();
            fail("环境检查输出过大");
        }
    });
    connect(&m_command, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
                m_commandTimeout.stop();
                m_commandOutput += m_command.readAllStandardOutput();
                auto callback = std::move(m_commandCallback);
                m_commandCallback = {};
                if (m_stopping) {
                    release();
                    return;
                }
                if (!callback)
                    return;
                try {
                    require(code == 0 && status == QProcess::NormalExit &&
                                m_commandOutput.size() <= 128 * 1024,
                            "本机环境检查失败");
                    callback(m_commandOutput);
                } catch (const std::exception &error) {
                    fail(QString::fromUtf8(error.what()));
                }
            });
    connect(&m_command, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_commandCallback = {};
            fail("缺少本机环境检查组件");
        }
    });
    connect(&m_probeTimer, &QTimer::timeout, this, &HostManager::probe);
    connect(&m_api, &HostApi::startupProbed, this, &HostManager::startupProbed);
    connect(&m_files, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (m_preparing && !m_stopping && !m_api.busy())
            m_probeTimer.start(0);
    });
    connect(&m_api, &HostApi::completed, this, [this](const QJsonObject &record, const QString &error) {
        auto callback = std::move(m_reply);
        m_reply = {};
        if (m_stopping)
            return;
        try {
            if (callback)
                callback(record, error);
        } catch (const std::exception &problem) {
            if (m_preparing)
                fail(QString::fromUtf8(problem.what()));
            else
                emit notice(QString::fromUtf8(problem.what()), true);
        }
        emit changed();
    });
    connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int, QProcess::ExitStatus) {
                if (m_restart && !m_stopping) {
                    m_restart = false;
                    try {
                        launch(m_address);
                    } catch (const std::exception &error) {
                        fail(QString::fromUtf8(error.what()));
                    }
                    return;
                }
                if (!m_stopping)
                    emit notice("本机远控组件已退出，请检查诊断后重试。", true);
                release();
            });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail("无法启动本机原生远控组件");
    });
}
HostManager::~HostManager() {
    stop();
    if (m_command.state() != QProcess::NotRunning) {
        m_command.kill();
        m_command.waitForFinished(1000);
    }
    if (m_process.state() != QProcess::NotRunning) {
        ::kill(m_process.processId(), SIGUSR1);
        m_process.waitForFinished(1500);
    }
    if (m_lock >= 0)
        ::close(m_lock);
}
void HostManager::command(const QString &program, const QStringList &arguments,
                          std::function<void(const QByteArray &)> callback) {
    m_commandOutput.clear();
    m_commandCallback = std::move(callback);
    m_command.setProcessChannelMode(QProcess::SeparateChannels);
    m_command.setStandardErrorFile(QProcess::nullDevice());
    m_commandTimeout.start(5000);
    m_command.start(program, arguments);
}
void HostManager::start(const QString &network) {
    if (active() || m_preparing || m_stopping)
        return;
    try {
        require(geteuid() != 0 && !qEnvironmentVariable("DISPLAY").isEmpty() &&
                    qEnvironmentVariable("XDG_SESSION_TYPE", "x11") == "x11",
                "请在普通用户已登录的 X11 桌面打开本机被控");
        require(QDir::isAbsolutePath(m_profile) && QDir::isAbsolutePath(m_runtime),
                "本机配置与运行时路径必须是绝对路径");
        const bool existed = QFileInfo::exists(m_profile);
        require(!QFileInfo(m_profile).isSymLink() && QDir().mkpath(m_profile), "无法准备本机私有目录");
        if (!existed)
            require(QFile::setPermissions(m_profile, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
                    "无法设置本机目录权限");
        struct stat directory{};
        require(::lstat(QFile::encodeName(m_profile), &directory) == 0 && S_ISDIR(directory.st_mode) &&
                    directory.st_uid == getuid() && !(directory.st_mode & 0077),
                "本机配置目录必须仅属于当前用户");
        m_lock = ::open(QFile::encodeName(m_profile + "/owner.lock"),
                        O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
        struct stat lock{};
        require(m_lock >= 0 && ::fstat(m_lock, &lock) == 0 && S_ISREG(lock.st_mode) &&
                    lock.st_uid == getuid() && lock.st_nlink == 1 && !(lock.st_mode & 0077) &&
                    ::flock(m_lock, LOCK_EX | LOCK_NB) == 0,
                "远岚已在另一个窗口管理本机服务，或所有权锁异常");
        m_explicitNetwork = !network.isEmpty();
        m_network = network;
        if (m_network.isEmpty()) {
            const auto path = m_profile + "/access-network";
            m_network = QFileInfo::exists(path) ? QString::fromUtf8(readBounded(path, 32)).trimmed() : "lan";
        }
        require(m_network == "lan" || m_network == "tailnet", "已保存的接入网络无效，未回退其他网络");
        const auto manifest = jsonObject([](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                throw Error("完整运行组件缺失");
            return file.read(512 * 1024 + 1);
        }(m_runtime + "/manifest.json"));
        require(manifest["format"] == 1 && manifest["architecture"] == "amd64" &&
                    QFileInfo(m_runtime + "/bin/sunshine").isExecutable(),
                "运行组件不完整或版本不兼容");
        m_preparing = true;
        m_passwordAttempted = false;
        m_certificate = QSslCertificate();
        m_address.clear();
        emit changed();
        emit notice("正在核对本机屏幕与网络…", false);
        command("/usr/bin/xrandr", {"--query"}, [this](const QByteArray &output) {
            prepareProfile(parseOutputs(output));
            if (m_network == "tailnet")
                command(QStandardPaths::findExecutable("tailscale"), {"status", "--json"},
                        [this](const QByteArray &state) {
                            const auto object = jsonObject(state);
                            require(object["BackendState"] == "Running", "本机 Tailscale 未连接");
                            for (const auto &value : object["Self"].toObject()["TailscaleIPs"].toArray()) {
                                QHostAddress ip(value.toString());
                                if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                                    ip.isInSubnet(QHostAddress("100.64.0.0"), 10)) {
                                    m_address = ip.toString();
                                    break;
                                }
                            }
                            require(!m_address.isEmpty(), "没有已连接的 Tailscale IPv4");
                            launch("127.0.0.1");
                        });
            else
                command("/usr/sbin/ip", {"-j", "-4", "route", "show", "default"},
                        [this](const QByteArray &routes) {
                            QVector<HostInterface> choices;
                            for (const auto &interface : QNetworkInterface::allInterfaces()) {
                                if (!(interface.flags() & QNetworkInterface::IsUp) ||
                                    interface.flags() & QNetworkInterface::IsLoopBack)
                                    continue;
                                for (const auto &entry : interface.addressEntries())
                                    choices.append(
                                        {interface.index(), interface.name(), entry.ip().toString()});
                            }
                            const auto selected = selectInterface(choices, routes);
                            m_address = selected.address;
                            m_interface = selected.index;
                            launch("127.0.0.1");
                        });
        });
    } catch (const std::exception &error) {
        fail(QString::fromUtf8(error.what()));
    }
}
void HostManager::prepareProfile(const QVector<HostOutput> &outputs) {
    require(!outputs.isEmpty(), "没有活动的 X11 采集屏幕");
    const auto directory = m_profile + "/sunshine";
    const auto config = directory + "/sunshine.conf";
    if (!QFileInfo::exists(config)) {
        require(!QFileInfo::exists(directory) && !QFileInfo(directory).isSymLink(),
                "检测到未完成的旧配置，未覆盖");
        QVector<QString> primary;
        for (const auto &output : outputs)
            if (output.primary)
                primary.append(output.name);
        require(primary.size() == 1 || outputs.size() == 1,
                "无法唯一确定采集屏幕，请先在系统显示设置中选择主屏");
        m_output = primary.size() == 1 ? primary[0] : outputs[0].name;
        QTemporaryDir stage(m_profile + "/.prepare.XXXXXX");
        require(stage.isValid(), "无法准备初始配置");
        const auto content = QString("# FarLoom managed initial profile\nsunshine_name = FarLoom\ncapture = "
                                     "x11\noutput_name = %1\nbind_address = 127.0.0.1\naddress_family = "
                                     "ipv4\nupnp = disabled\norigin_web_ui_allowed = pc\nwan_encryption_mode "
                                     "= 2\nlan_encryption_mode = 2\nsystem_tray = disabled\nport = 47989\n")
                                 .arg(m_output)
                                 .toUtf8();
        writePrivate(stage.filePath("sunshine.conf"), content);
        writePrivate(stage.filePath("apps.json"), "{\"env\":{},\"apps\":[{\"name\":\"Desktop\"}]}\n");
        require(QDir().rename(stage.path(), directory), "初始配置目录已改变，未覆盖");
        stage.setAutoRemove(false);
    }
    struct stat directoryState{};
    require(::lstat(QFile::encodeName(directory), &directoryState) == 0 && S_ISDIR(directoryState.st_mode) &&
                directoryState.st_uid == getuid() && !(directoryState.st_mode & 0077),
            "本机服务目录权限异常");
    const auto bytes = readBounded(config);
    m_output = configuredOutput(bytes);
    int matches = 0;
    for (const auto &output : outputs)
        matches += output.name == m_output;
    require(matches == 1, "原采集屏幕已断开，未改为采集其他屏幕");
    for (const auto &setting : QVector<QPair<QString, QString>>{{"cert", "credentials/cacert.pem"},
                                                                {"pkey", "credentials/cakey.pem"}}) {
        auto found = QRegularExpression("^[ \\t]*" + setting.first + "[ \\t]*=([^\\r\\n]*)",
                                        QRegularExpression::MultilineOption)
                         .globalMatch(QString::fromUtf8(bytes));
        if (found.hasNext()) {
            require(found.next().captured(1).trimmed() == setting.second && !found.hasNext(),
                    "已有自定义证书路径，未改变或替换身份");
        }
    }
    readBounded(directory + "/apps.json");
    const auto cert = directory + "/credentials/cacert.pem", key = directory + "/credentials/cakey.pem";
    if (QFileInfo::exists(directory + "/credentials") || QFileInfo(directory + "/credentials").isSymLink()) {
        struct stat credentials{};
        require(::lstat(QFile::encodeName(directory + "/credentials"), &credentials) == 0 &&
                    S_ISDIR(credentials.st_mode) && credentials.st_uid == getuid() &&
                    !(credentials.st_mode & 0077),
                "本机证书目录异常");
    }
    const bool established = QFileInfo::exists(directory + "/sunshine_state.json");
    if (established || QFileInfo::exists(cert) || QFileInfo::exists(key)) {
        require(regularPrivate(cert, false, true) && regularPrivate(key),
                "原本机证书或私钥缺失，未生成替代身份");
        m_certificate = QSslCertificate(readBounded(cert, 16384, true));
        require(!m_certificate.isNull(), "原本机证书无效");
        const auto pem = readBounded(cert, 16384, true), privateKey = readBounded(key, 16384);
        std::unique_ptr<BIO, decltype(&BIO_free)> certBio(BIO_new_mem_buf(pem.constData(), pem.size()),
                                                          BIO_free),
            keyBio(BIO_new_mem_buf(privateKey.constData(), privateKey.size()), BIO_free);
        require(bool(certBio) && bool(keyBio), "无法检查本机证书");
        std::unique_ptr<X509, decltype(&X509_free)> certificate(
            PEM_read_bio_X509(certBio.get(), nullptr, nullptr, nullptr), X509_free);
        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> signingKey(
            PEM_read_bio_PrivateKey(keyBio.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
        require(bool(certificate) && bool(signingKey) &&
                    X509_check_private_key(certificate.get(), signingKey.get()) == 1,
                "本机证书与私钥不匹配，未替换身份");
    }
    m_identity = identity(m_profile);
}
bool HostManager::adminReady() const {
    const auto path = m_profile + "/sunshine/sunshine_state.json";
    if (!QFileInfo::exists(path))
        return false;
    const auto record = jsonObject(readBounded(path));
    return !record["username"].toString().isEmpty() && !record["password"].toString().isEmpty() &&
           !record["salt"].toString().isEmpty();
}
void HostManager::launch(const QString &address) {
    QTcpServer port;
    require(port.listen(QHostAddress(address), 47990), "已有服务占用本机管理端口，未修改或停止该服务");
    port.close();
    m_bound = address;
    m_startDeadline.restart();
    m_preparing = true;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("LD_LIBRARY_PATH", m_runtime + "/lib");
    environment.insert("QT_PLUGIN_PATH", m_runtime + "/plugins");
    environment.insert("CONFIGURATION_DIRECTORY", m_profile);
    environment.insert("SUNSHINE_MIGRATE_CONFIG", "0");
    environment.insert("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/dev/null");
    m_process.setProcessEnvironment(environment);
    m_process.setProcessChannelMode(QProcess::MergedChannels);
    const auto log = m_profile + "/startup.log";
    require(regularPrivate(log, true), "诊断日志路径异常");
    writePrivate(log, {});
    m_process.setStandardOutputFile(log, QIODevice::Append);
    m_process.setStandardInputFile(QProcess::nullDevice());
    QStringList args{"--native-host-child",
                     "/usr/bin/setpriv",
                     "--no-new-privs",
                     "--",
                     m_runtime + "/bin/sunshine",
                     m_profile + "/sunshine/sunshine.conf",
                     "bind_address=" + address,
                     "address_family=ipv4",
                     "origin_web_ui_allowed=pc",
                     "upnp=disabled",
                     "capture=x11",
                     "output_name=" + m_output,
                     "system_tray=disabled",
                     "min_log_level=2",
                     "lan_encryption_mode=2",
                     "wan_encryption_mode=2",
                     "port=47989",
                     "file_apps=apps.json",
                     "file_state=sunshine_state.json",
                     "credentials_file=sunshine_state.json",
                     "cert=credentials/cacert.pem",
                     "pkey=credentials/cakey.pem",
                     "sunshine_name=" + QSysInfo::machineHostName().left(64)};
    m_process.start(QCoreApplication::applicationFilePath(), args);
    m_files.addPath(m_profile + "/sunshine");
    m_probeTimer.start(100);
}
void HostManager::probe() {
    if (m_stopping || !m_preparing || m_api.busy() || m_advertisement.busy() || m_advertisement.active())
        return;
    try {
        require(m_startDeadline.elapsed() < 25000, "本机原生组件准备超时，请查看诊断后重试");
        require(m_process.state() != QProcess::NotRunning, "本机原生组件未能启动");
        const auto path = m_profile + "/sunshine/credentials/cacert.pem";
        if (!QFileInfo::exists(path)) {
            m_probeTimer.start(250);
            return;
        }
        const auto certificate = QSslCertificate(readBounded(path, 16384, true));
        require(!certificate.isNull(), "本机 TLS 身份无效");
        require(m_certificate.isNull() || m_certificate == certificate,
                "本机证书在启动期间改变，未发送管理凭据");
        m_certificate = certificate;
        m_api.configure(QHostAddress(m_bound), m_certificate, m_identity["username"].toString(),
                        m_identity["password"].toString());
        m_api.probeStartup();
    } catch (const std::exception &error) {
        fail(QString::fromUtf8(error.what()));
    }
}
void HostManager::startupProbed(HostApi::StartupStatus status) {
    if (m_stopping || !m_preparing) return;
    try {
        require(m_startDeadline.elapsed() < 25000, "本机原生组件准备超时，请查看诊断后重试");
        if (status == HostApi::StartupStatus::Authorized) {
            if (m_bound == "127.0.0.1") {
                m_restart = true;
                m_process.terminate();
            } else if (m_network == "lan") {
                m_advertisement.start(m_interface);
            } else {
                becameReady();
            }
        } else if (status == HostApi::StartupStatus::NeedsSetup && m_bound == "127.0.0.1" &&
                   !m_passwordAttempted && !adminReady()) {
            m_passwordAttempted = true;
            const auto password = m_identity["password"];
            query("POST", "/api/password",
                  {{"currentUsername", ""},
                   {"currentPassword", ""},
                   {"newUsername", m_identity["username"]},
                   {"newPassword", password},
                   {"confirmNewPassword", password}},
                  {}, false, [this](const QJsonObject &, const QString &) { m_probeTimer.start(200); });
        } else {
            m_probeTimer.start(250);
        }
    } catch (const std::exception &error) {
        fail(QString::fromUtf8(error.what()));
    }
}
void HostManager::becameReady() {
    try {
        if (m_explicitNetwork)
            writePrivate(m_profile + "/access-network", m_network.toUtf8() + '\n');
        m_accountUuid.clear();
        try {
            m_accountUuid = clientBindingState(m_profile)["root"].toObject()["uniqueid"].toString();
        } catch (const Error &) { /* Older profiles can still serve manual pairings. */ }
        m_preparing = false;
        m_ready = true;
        emit notice("本机已准备好 · " + m_address, false);
        emit changed();
    } catch (const std::exception &error) {
        fail(QString::fromUtf8(error.what()));
    }
}
QJsonObject HostManager::accountHost() const {
    if (!ready() || m_certificate.isNull() || m_accountUuid.isEmpty()) return {};
    return {{"address", m_address}, {"uuid", m_accountUuid}, {"pem", QString::fromLatin1(m_certificate.toPem())}};
}
void HostManager::setAccountLeases(const QJsonArray &certificates, std::function<void(bool)> done) {
    if (busy() || !ready() || m_accountUuid.isEmpty()) { done(false); return; }
    const auto host = m_accountUuid;
    query("GET", "/api/csrf-token", {}, {}, true, [=](const QJsonObject &reply, const QString &err) {
        if (!err.isEmpty() || !ready() || m_accountUuid != host || !reply["csrf_token"].isString()) { done(false); return; }
        query("POST", "/api/account/leases", {{"host",host},{"certificates",certificates}}, reply["csrf_token"].toString(),
              true, [done](const QJsonObject &result, const QString &failure) { done(failure.isEmpty() && result["status"] == true); });
    });
}
void HostManager::query(const QString &method, const QString &path, const QJsonObject &body,
                        const QString &token, bool authenticate,
                        std::function<void(const QJsonObject &, const QString &)> callback) {
    require(!m_api.busy(), "上一管理请求尚未完成");
    m_reply = std::move(callback);
    m_api.request(method, path, body, token, authenticate,
                  path == "/api/pin" && method == "POST" ? 20000 : 5000);
    emit changed();
}
void HostManager::refreshPairings() {
    if (!ready() || busy())
        return;
    query("GET", "/api/pin", {}, {}, true, [this](const QJsonObject &record, const QString &error) {
        if (!error.isEmpty())
            throw Error(error);
        emit pairings(parsePairings(record));
    });
}
void HostManager::refreshClients() {
    if (!ready() || busy())
        return;
    query("GET", "/api/clients/list", {}, {}, true, [this](const QJsonObject &record, const QString &error) {
        if (!error.isEmpty())
            throw Error(error);
        emit clients(localClients(record));
    });
}
bool HostManager::validAlias(const QString &alias) {
    static const QRegularExpression pattern("\\A[\\p{L}\\p{N}][\\p{L}\\p{M}\\p{N} ._-]{0,31}\\z");
    return alias.isEmpty() || (!alias.endsWith(' ') && pattern.match(alias.normalized(QString::NormalizationForm_C)).hasMatch());
}
void HostManager::approve(const QString &id, const QString &pin, const QString &alias) {
    if (!ready() || busy())
        return;
    if (!QRegularExpression("^[0-9]{4}$").match(pin).hasMatch()) {
        emit notice("请输入另一台设备显示的四位配对码。", true);
        return;
    }
    if (!validAlias(alias)) {
        emit notice("设备备注无效，未批准配对。", true);
        return;
    }
    query("GET", "/api/pin", {}, {}, true, [this, id, pin, alias](const QJsonObject &record, const QString &error) {
        if (!error.isEmpty())
            throw Error(error);
        QJsonObject selected;
        for (const auto &entry : parsePairings(record))
            if (entry.toObject()["id"] == id)
                selected = entry.toObject();
        require(!selected.isEmpty(), "配对请求已过期，请在控制端重试");
        require(!selected["ambiguous_name"].toBool(true), "有同名配对请求，请在其他控制端取消后重试");
        query("GET", "/api/csrf-token", {}, {}, true,
              [this, selected, pin, alias](const QJsonObject &token, const QString &error) {
                  if (!error.isEmpty())
                      throw Error(error);
                  query("POST", "/api/pin",
                        {{"pairing_id", selected["id"]},
                         {"name", alias.isEmpty() ? selected["name"] : QJsonValue(alias.normalized(QString::NormalizationForm_C))},
                         {"pin", pin}},
                        text(token["csrf_token"]), true,
                        [this](const QJsonObject &reply, const QString &error) {
                            if (!error.isEmpty())
                                throw Error(error);
                            require(reply["status"].isBool() && reply["status"].toBool(),
                                    "主机未接受此配对请求");
                            emit notice("已批准所选设备，请在控制端继续连接。", false);
                        });
              });
    });
}
void HostManager::setClientAccess(const QString &uuid, const QString &name, bool expectedEnabled, const QString &leaf) {
    if (!ready() || busy())
        return;
    query("GET", "/api/csrf-token", {}, {}, true, [=](const QJsonObject &reply, const QString &error) {
        if (!error.isEmpty()) throw Error(error);
        const auto token = text(reply["csrf_token"]);
        query("GET", "/api/clients/list", {}, {}, true, [=](const QJsonObject &list, const QString &error) {
            if (!error.isEmpty()) throw Error(error);
            require(matchesClientAccess(localClients(list), uuid, name, expectedEnabled, leaf), "设备身份、名称或授权状态已变化，未操作。");
            query("POST", "/api/clients/update", {{"uuid", uuid}, {"enabled", !expectedEnabled}}, token, true,
                  [=](const QJsonObject &result, const QString &error) {
                if (!error.isEmpty()) throw Error(error);
                require(result["status"] == true, "主机未确认更新，请重新查看已配对设备。");
                query("GET", "/api/clients/list", {}, {}, true, [=](const QJsonObject &after, const QString &error) {
                    if (!error.isEmpty()) throw Error(error);
                    const auto rows = localClients(after);
                    require(matchesClientAccess(rows, uuid, name, !expectedEnabled, leaf), "无法核实更新后的设备授权，请重新查看。");
                    emit clients(rows);
                    emit notice(expectedEnabled ? "已暂停所选设备的连接权限。" : "已恢复所选设备的连接权限。", false);
                });
            });
        });
    });
}
void HostManager::revoke(const QString &uuid) {
    if (!ready() || busy())
        return;
    query("GET", "/api/clients/list", {}, {}, true,
          [this, uuid](const QJsonObject &record, const QString &error) {
              if (!error.isEmpty())
                  throw Error(error);
              bool found = false;
              for (const auto &entry : parseClients(record))
                  found |= entry.toObject()["uuid"] == uuid;
              require(found, "所选设备已不在配对列表中");
              query("GET", "/api/csrf-token", {}, {}, true,
                    [this, uuid](const QJsonObject &token, const QString &error) {
                        if (!error.isEmpty())
                            throw Error(error);
                        query("POST", "/api/clients/unpair", {{"uuid", uuid}}, text(token["csrf_token"]),
                              true, [this, uuid](const QJsonObject &, const QString &error) {
                                  if (!error.isEmpty())
                                      throw Error(error);
                                  query("GET", "/api/clients/list", {}, {}, true,
                                        [this, uuid](const QJsonObject &record, const QString &error) {
                                            if (!error.isEmpty())
                                                throw Error(error);
                                            const auto rows = localClients(record);
                                            for (const auto &entry : rows)
                                                require(entry.toObject()["uuid"] != uuid,
                                                        "主机尚未确认撤销成功");
                                            emit clients(rows);
                                            emit notice("已解除所选设备的配对。", false);
                                        });
                              });
                    });
          });
}
void HostManager::fail(const QString &message) {
    emit notice(message, true);
    stop();
}
void HostManager::stop() {
    if (m_stopping)
        return;
    m_stopping = true;
    m_preparing = false;
    m_ready = false;
    m_restart = false;
    m_reply = {};
    m_advertisement.stop();
    m_api.cancel();
    m_probeTimer.stop();
    m_commandTimeout.stop();
    m_commandCallback = {};
    if (m_command.state() != QProcess::NotRunning)
        m_command.kill();
    if (m_process.state() != QProcess::NotRunning)
        m_process.terminate();
    else if (m_command.state() == QProcess::NotRunning)
        release();
    emit changed();
}
void HostManager::release() {
    if (m_process.state() != QProcess::NotRunning || m_command.state() != QProcess::NotRunning)
        return;
    m_reply = {};
    m_advertisement.stop();
    m_api.cancel();
    m_probeTimer.stop();
    m_preparing = m_ready = m_stopping = m_restart = false;
    if (!m_files.directories().isEmpty())
        m_files.removePaths(m_files.directories());
    if (m_lock >= 0) {
        ::close(m_lock);
        m_lock = -1;
    }
    m_identity = {};
    m_certificate = QSslCertificate();
    m_address.clear();
    emit changed();
    emit stopped();
}
} // namespace FarLoom
