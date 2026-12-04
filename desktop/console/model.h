#pragma once

#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <stdexcept>
#include <functional>

namespace FarLoom {
class Error : public std::runtime_error {
public:
    explicit Error(const QString &message) : std::runtime_error(message.toUtf8().constData()) {}
};
QJsonObject jsonObject(const QByteArray &data);
QString text(const QJsonValue &value, int maximum = 2048, bool token = false);
int integer(const QJsonValue &value, int minimum, int maximum);
QString normalizedAddress(const QString &value);
QString requestId();

struct Settings {
    QJsonObject record;
    static Settings fromRecord(const QJsonObject &record);
    static Settings profile(const QString &profile);
    static int parseAutoBitrateFloor(const QJsonValue &value, int ceilingKbps);
    int autoBitrateFloorKbps() const;
    void setBitrateKbps(int kbps);
    QStringList arguments() const;
    QString summary() const;
    int number(const char *name) const { return record.value(QLatin1String(name)).toInt(); }
};
struct Device {
    QJsonObject record;
    QString name, address;
    Settings settings;
    static Device fromRecord(const QJsonObject &record);
};
class DeviceStore {
public:
    explicit DeviceStore(QString path);
    QVector<Device> devices() const;
    void saveSettings(const Device &expected, const Settings &settings) const;
    void add(const Device &device) const;
    void rename(const Device &expected, const QString &name) const;
    void remove(const Device &expected) const;
    QString path() const { return m_path; }
private:
    QJsonObject read() const;
    void mutate(const std::function<void(QJsonObject &)> &change) const;
    QString m_path;
};

struct App { int id; QString name; };
struct Snapshot {
    QString uuid, name;
    int current = 0;
    QVector<App> apps;
    static Snapshot fromEvent(const QJsonObject &event, const QString &expectedUuid = {});
    App desktop() const;
    App active() const;
    bool contains(const App &app) const;
};
QJsonObject eventRecord(const QByteArray &line, const QString &token);
void validateCapabilities(const QJsonObject &event);
void validateVideo(const QJsonObject &event, const Settings &settings, bool alreadyRendered, bool resume);
QJsonObject videoPipeline(const QJsonObject &event);
}
