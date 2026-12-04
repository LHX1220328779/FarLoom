#include "discovery.h"
#include <QFileInfo>
#include <QHostAddress>
#include <QMap>
#include <algorithm>

namespace FarLoom {
namespace {
constexpr int maximumBytes = 128 * 1024;

QString serviceName(const QByteArray &encoded) {
    QByteArray bytes;
    for (int i = 0; i < encoded.size(); ++i) {
        if (encoded[i] != '\\') { bytes += encoded[i]; continue; }
        if (i + 3 >= encoded.size()) return {};
        int value = 0;
        for (int j = 1; j <= 3; ++j) {
            const char c = encoded[i + j];
            if (c < '0' || c > '9') return {};
            value = value * 10 + c - '0';
        }
        if (value > 255) return {};
        bytes += char(value);
        i += 3;
    }
    if (bytes.isEmpty() || bytes.size() > 128) return {};
    const auto name = QString::fromUtf8(bytes);
    if (name.toUtf8() != bytes || name.trimmed().isEmpty()) return {};
    for (const auto point : name.toUcs4()) {
        const auto category = QChar::category(point);
        if (category == QChar::Other_Control || category == QChar::Other_Format ||
            category == QChar::Other_Surrogate || category == QChar::Other_PrivateUse ||
            category == QChar::Other_NotAssigned) return {};
    }
    return name;
}
}

Discovery::Discovery(QObject *parent) : QObject(parent) {
    m_timeout.setSingleShot(true);
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    m_process.setWorkingDirectory("/");
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &Discovery::read);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_process.readAllStandardError(); });
    connect(&m_process, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, &Discovery::finish);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) complete({}, "无法启动设备发现，请检查本机发现服务。");
    });
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        if (!m_busy) return;
        m_error = "设备发现超时，请重试或输入设备地址。";
        m_process.kill();
    });
}

Discovery::~Discovery() {
    m_timeout.stop();
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(1000);
    }
}

void Discovery::start(const QString &program, int timeoutMs) {
    if (m_busy || m_process.state() != QProcess::NotRunning) return;
    m_busy = true;
    m_cancelled = false;
    m_output.clear();
    m_error.clear();
    if (!QFileInfo(program).isAbsolute() || !QFileInfo(program).isExecutable()) {
        complete({}, "设备发现组件不可用，可以输入设备地址继续。");
        return;
    }
    m_timeout.start(std::clamp(timeoutMs, 1, 8000));
    m_process.start(program, {"-rtplk", "_nvstream._tcp"});
}

void Discovery::cancel() {
    if (!m_busy) return;
    m_cancelled = true;
    m_timeout.stop();
    m_process.kill();
}

void Discovery::read() {
    const auto bytes = m_process.readAllStandardOutput();
    if (!m_busy || !m_error.isEmpty() || m_cancelled) return;
    if (bytes.size() > maximumBytes - m_output.size()) {
        m_error = "设备发现结果过多，请缩小网络范围或输入地址。";
        m_process.kill();
        return;
    }
    m_output += bytes;
}

void Discovery::finish(int code, QProcess::ExitStatus status) {
    read();
    if (!m_busy) return;
    if (m_cancelled) { complete({}, {}); return; }
    if (!m_error.isEmpty()) { complete({}, m_error); return; }
    if (status != QProcess::NormalExit || code != 0) {
        complete({}, "暂时无法发现设备，请确认两端处于同一网络。");
        return;
    }
    complete(parse(m_output), {});
}

void Discovery::complete(const QVector<DiscoveredDevice> &devices, const QString &error) {
    if (!m_busy) return;
    m_timeout.stop();
    m_busy = false;
    m_output.clear();
    emit completed(devices, error);
}

QVector<DiscoveredDevice> Discovery::parse(const QByteArray &output) {
    if (output.size() > maximumBytes) return {};
    QMap<QString,QString> addresses;
    for (auto line : output.split('\n')) {
        if (line.endsWith('\r')) line.chop(1);
        const auto fields = line.split(';');
        if (fields.size() < 9 || fields[0] != "=" || fields[2] != "IPv4" ||
            fields[4] != "_nvstream._tcp" || fields[8] != "47989") continue;
        const auto name = serviceName(fields[3]);
        const auto address = QString::fromLatin1(fields[7]);
        const QHostAddress ip(address);
        if (name.isEmpty() || ip.protocol() != QAbstractSocket::IPv4Protocol || ip.toString() != address ||
            ip.isNull() || ip.isLoopback() || ip.isMulticast() || ip == QHostAddress(QHostAddress::Broadcast)) continue;
        if (!addresses.contains(address) && addresses.size() < 512) addresses.insert(address,name);
    }
    QVector<DiscoveredDevice> found;
    for (auto i = addresses.cbegin(); i != addresses.cend(); ++i) found.push_back({i.value(),i.key()});
    std::sort(found.begin(),found.end(),[](const DiscoveredDevice &a,const DiscoveredDevice &b) {
        const int names = QString::compare(a.name,b.name,Qt::CaseInsensitive);
        return names == 0 ? a.address < b.address : names < 0;
    });
    return found;
}
}
