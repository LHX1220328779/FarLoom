#pragma once
#include "studiomodel.h"
#include "../console/controller.h"
#include <QPointer>
#include <QJsonArray>

class StudioSession final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool preview READ preview CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool rendered READ rendered NOTIFY changed)
    Q_PROPERTY(QVariantMap firstRenderSample READ firstRenderSample NOTIFY changed)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed)
    Q_PROPERTY(bool confirmResume READ confirmResume NOTIFY changed)
    Q_PROPERTY(bool exitRequested READ exitRequested NOTIFY changed)
    Q_PROPERTY(bool retryable READ retryable NOTIFY changed)
    Q_PROPERTY(bool deviceSaved READ deviceSaved NOTIFY changed)
    Q_PROPERTY(bool softwareDecoder READ softwareDecoder NOTIFY changed)
    Q_PROPERTY(bool canChooseSoftware READ canChooseSoftware NOTIFY changed)
    Q_PROPERTY(bool softwareRetryAvailable READ softwareRetryAvailable NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString detail READ detail NOTIFY changed)
    Q_PROPERTY(QString pin READ pin NOTIFY changed)
    Q_PROPERTY(QStringList apps READ apps NOTIFY catalogChanged)
public:
    StudioSession(StudioModel &model, bool preview);
    bool preview() const { return m_preview; }
    bool busy() const { return m_operation != None; }
    bool failed() const { return m_failed; }
    bool rendered() const { return m_rendered; }
    QVariantMap firstRenderSample() const { return m_rendered && m_controller ? m_controller->firstRenderSample().toVariantMap() : QVariantMap{}; }
    bool stopping() const { return m_stopping; }
    bool confirmResume() const { return m_confirm; }
    bool exitRequested() const { return m_exit; }
    bool retryable() const { return !busy() && m_retry; }
    bool deviceSaved() const { return !busy() && m_deviceSaved; }
    bool softwareDecoder() const { return m_software; }
    bool canChooseSoftware() const { return !m_preview && !busy() && m_device && !m_catalog.apps.isEmpty() && m_device->settings.record["decoder"] == "auto"; }
    bool softwareRetryAvailable() const { return retryable() && canChooseSoftware() && m_offerSoftware && !m_software; }
    QString title() const { return m_title; }
    QString detail() const { return m_detail; }
    QString pin() const { return m_pin; }
    QStringList apps() const;
    QJsonObject displayState() const;
    QJsonObject tuningState() const;
    bool tune(const QString &command, int percent = 0);
    void connectDesktop();
    bool connectAccount(const QJsonObject &host, const QString &config, const QJsonObject &quality, bool withCode);
    bool accountSession() const { return !m_accountConfig.isEmpty(); }
    QString targetName() const { return m_device ? m_device->name : QString{}; }
    QJsonObject activeQuality() const;
    bool changeQuality(const QJsonObject &draft);
    bool pasteClipboard();
    QString clipboardStatus() const { return m_clipboardStatus; }
    bool reconfiguring() const { return m_qualityChange.has_value(); }
    QString qualityChangeError() const { return m_qualityChangeError; }
    void openDisplays();
    void refreshDisplays();
    void switchDisplay(const QString &id);
    void closeDisplays();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void inspect();
    Q_INVOKABLE void pair(const QString &name, const QString &address, bool existing);
    Q_INVOKABLE void launch(int index);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void retryWithSoftware();
    Q_INVOKABLE void setSoftwareDecoder(bool selected);
    Q_INVOKABLE void setLiveMetrics(bool enabled);
    Q_INVOKABLE void resume(bool accept);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void answerExit(bool leave);
    void requestExit();
signals:
    void changed();
    void catalogChanged();
    void showCloseConfirmation();
    void safeToQuit();
    void controlsRequested();
    void viewerCommand(const QString &command);
    void connectionDiagnostic(FarLoom::Controller::Stage stage, FarLoom::Controller::Outcome outcome);
    void nativeCopySummary(const QJsonObject &values);
    void automaticBitrateAdjustment(const QString &reason, int percent, int encoderKbps);
    void accountFinished();
private:
    enum Operation { None, Inspect, Pair, Import, Stream };
    struct QualityChange {
        enum Phase { Disconnecting, Applying, Restoring };
        Phase phase = Disconnecting;
        FarLoom::Settings previous;
        FarLoom::Settings requested;
    };
    bool begin(Operation operation, bool continuing = false);
    bool resumeWithQuality(const FarLoom::Settings &settings);
    void finish();
    void error(const QString &message);
    void startApp(const FarLoom::App &app, bool chooseSoftware = false);
    void setCatalog(const FarLoom::Snapshot &snapshot);
    void requireCurrent() const;
    StudioModel &m_model;
    const bool m_preview;
    Operation m_operation = None;
    QPointer<FarLoom::Controller> m_controller;
    std::optional<FarLoom::Device> m_device;
    FarLoom::Snapshot m_catalog;
    std::optional<FarLoom::App> m_app;
    QString m_title, m_detail, m_pin, m_pairUuid, m_accountConfig;
    bool m_confirm = false, m_failed = false, m_stopping = false, m_retry = false, m_rendered = false;
    bool m_exit = false, m_quit = false;
    bool m_software = false, m_offerSoftware = false;
    bool m_liveMetrics = false;
    bool m_deviceSaved = false;
    bool m_accountWithCode = false;
    bool m_displayOpen = false, m_displayBusy = false;
    QJsonArray m_displays;
    QString m_displayError, m_displayTarget;
    QJsonObject m_tuning, m_sample;
    std::optional<QualityChange> m_qualityChange;
    QString m_qualityChangeError;
    QString m_clipboardStatus;
    bool m_localAudio = true, m_tuningRead = false;
    QString m_tuningPending, m_tuningError, m_autoRateError;
};
