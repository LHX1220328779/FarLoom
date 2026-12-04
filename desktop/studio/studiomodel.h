#pragma once

#include "../console/model.h"
#include <QObject>
#include <QVariant>
#include <optional>

class StudioModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool demo READ demo CONSTANT)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(int selectedIndex READ selectedIndex NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap quality READ quality NOTIFY qualityChanged)
    Q_PROPERTY(bool editing READ editing NOTIFY qualityChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY qualityChanged)
    Q_PROPERTY(QVariantList resolutions READ resolutions NOTIFY choicesChanged)
    Q_PROPERTY(QVariantList frameRates READ frameRates NOTIFY choicesChanged)
    Q_PROPERTY(QVariantList bitrates READ bitrates NOTIFY choicesChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorChanged)

public:
    explicit StudioModel(const QString &devicesPath = {}, bool demo = false, QObject *parent = nullptr);
    bool demo() const { return m_demo; }
    QVariantList devices() const { return m_publicDevices; }
    int selectedIndex() const { return m_selected; }
    QVariantMap quality() const;
    bool editing() const { return m_draft.has_value(); }
    bool dirty() const;
    QVariantList resolutions() const;
    QVariantList frameRates() const;
    QVariantList bitrates() const;
    QString errorText() const { return m_error; }
    FarLoom::Device currentForSession() const;
    bool selectSavedAddress(const QString &address);
    void requireNewAddress(const QString &address) const;
    void rememberAuthenticated(const FarLoom::Device &device, const QString &uuid);
    void lockSession(bool locked) { m_sessionLocked = locked; }

    Q_INVOKABLE bool selectDevice(int index);
    Q_INVOKABLE bool renameDevice(int index, const QString &name);
    Q_INVOKABLE bool removeDevice(int index);
    Q_INVOKABLE bool refresh();
    Q_INVOKABLE bool beginEdit();
    Q_INVOKABLE bool setResolution(int width, int height);
    Q_INVOKABLE bool setFps(int fps);
    Q_INVOKABLE bool setBitrate(int kbps);
    bool setHostAudio(bool enabled);
    bool setAutoBitrate(bool enabled);
    bool applyQuality(const QJsonObject &draft);
    Q_INVOKABLE void cancelEdit();
    Q_INVOKABLE bool saveEdit();

signals:
    void devicesChanged();
    void selectionChanged();
    void qualityChanged();
    void choicesChanged();
    void errorChanged();

private:
    const FarLoom::Device *selected() const;
    bool setRate(const char *key, int value, const QVariantList &choices);
    bool changeDevice(int index, const std::optional<QString> &name);
    void setError(const QString &message);
    void notifySelection();
    const bool m_demo;
    bool m_sessionLocked = false;
    FarLoom::DeviceStore m_store;
    QVector<FarLoom::Device> m_devices;
    QVariantList m_publicDevices;
    int m_selected = -1;
    std::optional<FarLoom::Settings> m_draft;
    QString m_error;
};
