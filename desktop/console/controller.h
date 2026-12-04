#pragma once
#include "model.h"
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QTimer>

namespace FarLoom {
class Controller : public QObject {
    Q_OBJECT
public:
    enum class Stage { CheckingClient, CheckingHost, AwaitingResume, RecheckingHost, VerifyingSession, SessionVerified, Launching,
        PlatformInitialization, NameResolution, AudioInitialization, RtspHandshake, ControlInitialization, VideoInitialization,
        InputInitialization, ControlEstablishment, VideoEstablishment, AudioEstablishment, InputEstablishment,
        Other, Connected, VideoReady, FirstRender };
    Q_ENUM(Stage)
    enum class Outcome { Progress, Cancelled, Disconnected, NativeFailed, Timeout, ProcessExited, ProcessStartFailed, InvalidEvidence };
    Q_ENUM(Outcome)
    explicit Controller(QString client, QObject *parent = nullptr);
    ~Controller() override;
    bool busy() const { return m_step != Step::Idle; }
    bool awaitingResume() const { return m_step == Step::Confirm; }
    bool sessionConnected() const { return m_sessionConnected; }
    bool localDisconnectConfirmed() const { return m_localDisconnectConfirmed; }
    QJsonObject firstRenderSample() const { return m_firstRender; }
    void setLiveMetrics(bool enabled) { m_liveMetrics = enabled; }
    void setSessionConfig(const QString &directory) { m_config = directory; }
    void inspect(const Device &device);
    void connectDesktop(const Device &device);
    void connectApplication(const Device &device, const App &app);
    void resumeApplication(const Device &device, const App &app);
    void pair(const Device &device);
    void answerResume(bool accepted);
    void cancel();
    void displays(const QString &command, const QString &target = {});
    bool tune(const QString &command, const QString &target = {});
    bool pasteClipboard();
signals:
    void busyChanged(bool busy);
    void notice(const QString &title, const QString &detail, bool error);
    void resumeRequired(const QString &host, const QString &application);
    void completed();
    void displayPickerRequested();
    void displayResult(const QJsonArray &outputs, int status);
    void tuningResult(const QString &command, const QJsonObject &values, int status);
    void tuningUpdated(const QJsonObject &values, int status);
    void clipboardResult(int status);
    void videoSample(const QJsonObject &values);
    void nativeCopySummary(const QJsonObject &values);
    void viewerPicture();
    void viewerCommand(const QString &command);
    void renderedChanged(bool rendered);
    void connectionDiagnostic(Stage stage, Outcome outcome);
    void verifiedSessionExitedBeforeRender();
    void pairingPin(const QString &pin);
    void hostInspected(const QString &address, const Snapshot &snapshot);
    void pairingComplete(const QString &address, const QString &uuid);
private:
    enum class Step { Idle, Capabilities, Pair, Inspect, Confirm, Session };
    void begin(const Device &device, bool connect, const App &app = {0,{}}, bool resumeOnly = false);
    void start(Step step, QStringList arguments, int timeout);
    void inspectCurrent();
    void startSession();
    void receive();
    void receiveDiagnostics();
    void consume(const QJsonObject &event);
    void finish(int code, QProcess::ExitStatus status);
    void fail(const QString &message, Outcome outcome = Outcome::InvalidEvidence);
    void idle(Outcome outcome = Outcome::InvalidEvidence);
    void reportStage(Stage stage);
    void control(const QString &command, const QString &target = {});
    QString m_client, m_token, m_error, m_inspectingUuid, m_config;
    QHash<QString,QPair<QString,QString>> m_controls;
    quint64 m_displayEpoch = 0;
    QHash<QString,quint64> m_controlEpochs;
    bool m_pickerOpen = false;
    QByteArray m_pending, m_stderr;
    const bool m_diagnostics;
    bool m_discardStderr = false;
    QProcess m_process;
    QTimer m_deadline, m_kill, m_metricsExpiry, m_clipboardTimeout;
    QString m_clipboardControl;
    Step m_step = Step::Idle;
    Stage m_stage = Stage::CheckingClient;
    Outcome m_outcome = Outcome::Progress;
    QSet<Stage> m_reportedStages;
    Device m_device;
    Snapshot m_snapshot, m_confirmed;
    QJsonObject m_firstRender;
    bool m_liveMetrics = true;
    App m_app{0,{}};
    QHash<QString,QString> m_identities;
    int m_records = 0;
    bool m_connect = false, m_resume = false, m_confirmedResume = false, m_resumeOnly = false;
    bool m_rendered = false, m_inspected = false, m_disconnected = false, m_cancelledEvent = false;
    bool m_sessionConnected = false;
    bool m_disconnectAcknowledged = false, m_localDisconnectConfirmed = false;
    bool m_stopping = false, m_capabilities = false;
    bool m_pairing = false, m_paired = false, m_hasPairing = false;
    App m_selected{0,{}};
    QString m_pairUuid;
};
}
