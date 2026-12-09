#pragma once

#include "ApiClient.h"
#include "ApiDefinitions.h"
#include "ApiCall.h"
#include "ApiExtract.h"
#include "ApiVariables.h"

#include <QHash>
#include <QMap>
#include <QObject>

#include <memory>
#include <optional>

class QAction;
class QMenu;
class QMenuBar;
class QWidget;

namespace wplus {

class ApiHistory;
class ApiOAuth;
class ApiTrustStore;
class ApiSecrets;
class ProgressCenter;

// The "API" menu: Manage APIs, the environments, then one entry per
// defined API. Running one asks for its parameters (if it has any), fills in the
// {{variables}}, sends the request in the background and reports the response
// (responseReady) or shows an error window with a diagnosis.
class ApiActions : public QObject
{
    Q_OBJECT

public:
    ~ApiActions() override;
    // `environmentsFile`: api-environments.json; `secrets`: the secret storage.
    ApiActions(ApiStore *store, QString environmentsFile, ApiSecrets *secrets, QMenuBar *menuBar, QAction *before,
               QWidget *parent);

    QMenu *menu() const { return m_menu; }
    ApiStore *store() const { return m_store; }
    ApiSecrets *secrets() const { return m_secrets; }
    ApiOAuth *oauth() const { return m_oauth; }
    // Certificates accepted on first use (<data>/api-trusted-certificates.json).
    ApiTrustStore *trust() const { return m_trust.get(); }
    // Read from the file when first needed.
    const ApiEnvironments &environments();
    bool setEnvironments(const ApiEnvironments &environments, QString *error = nullptr);
    void setActiveEnvironment(const QString &id);
    QString activeEnvironmentName(); // empty: none
    void setProgressCenter(ProgressCenter *progress) { m_progress = progress; }

    void manage();
    void manageEnvironments();
    void newFromCurl(); // a curl command becomes a new request in the manager
    // Asks for the parameters when the API has some, then sends it.
    void run(const QString &id);
    // `target`: the call document the answer replaces (null: a new document).
    void runWith(const QString &id, const QMap<QString, QString> &values, QObject *target = nullptr);
    // Sends a request as edited in a call document (placeholders already filled in from the
    // call); remaining {{variables}} are resolved; the authentication is not applied again.
    void sendEdited(const ApiCall &base, ApiRequest request, QObject *target);
    // Values taken from answers for this session only.
    const std::vector<ApiVariable> &sessionVariables() const { return m_session; }
    // The clock for lifetimes (tests set their own).
    std::function<QDateTime()> now = [] { return QDateTime::currentDateTimeUtc(); };
    ApiHistory *history() const { return m_history.get(); }
    // The call document that is current (the API menu enables Call Details and History).
    void setCurrentCall(std::function<ApiCallController *()> current) { m_currentCall = std::move(current); }
    void showHistory();
    // "id=2, name=x": the values that make a call different from another one.
    static QString summary(const ApiDefinition &definition, const QMap<QString, QString> &values);

    // Runs every request of a group (and its sub-groups) one after another: with the
    // parameter values used last (or their defaults), without documents or error windows; values
    // taken from answers go to the requests after them. Requests with a required parameter
    // that has no value are skipped. The results come as signals.
    void runGroup(const QString &groupId);
    void stopGroupRun();
    bool isRunningGroup() const { return m_batch != nullptr; }
    // The requests of a group, depth first.
    static std::vector<const ApiNode *> requestsOf(const ApiNode &group);

    // For plugins (PluginHost::sendApiRequest): runs the request `id` with `values`, or
    // `adHoc` (a request of the plugin's own: no groups, no authentication but its headers),
    // without documents or windows; the answer goes to the history. `done` once: the record of
    // the answer (secrets as placeholders), or the problem that kept it from being sent.
    struct QuietResult
    {
        QString problem;
        std::optional<ApiCall> call;
    };
    void runQuietly(const QString &id, const QMap<QString, QString> &values, std::function<void(const QuietResult &)> done,
                    std::optional<ApiDefinition> adHoc = std::nullopt);
    const ApiNode *findGroup(const QString &id) const;

signals:
    void responseReady(const wplus::ApiDefinition &api, const wplus::ApiResponse &response, const QString &summary);
    void environmentChanged();
    // A call finished with an answer (status < 400): `sent` is the request exactly as sent
    // (memory only); `target` as given to runWith().
    void callFinished(const wplus::ApiCall &call, const wplus::ApiRequest &sent, QObject *target);
    // From API -> History: open an old call, or compare it with the current call document.
    void historyOpenRequested(const wplus::ApiCall &call);
    void historyCompareRequested(const wplus::ApiCall &call, wplus::ApiCallController *current);
    void statusMessage(const QString &text); // e.g. values taken from an answer
    // A group run: started with the names of its requests, one result per request
    // (`call` empty when it was not sent), finished (or stopped).
    void groupRunStarted(const QString &groupId, const QString &groupName, const QStringList &requestNames);
    void groupRunResult(int index, bool ok, bool skipped, const QString &text, const std::optional<wplus::ApiCall> &call);
    void groupRunFinished(bool stopped);

private:
    void fillMenu();
    void addNodes(QMenu *menu, const std::vector<ApiNode> &nodes);
    void addEnvironmentMenu();
    struct Call;
    // Where a run without windows reports (a group run, a plugin): the problems that keep a
    // request from being sent, and every answer (also of a request run first).
    struct Sink
    {
        std::function<void(const QString &)> problem;
        std::function<void(const ApiCall &)> answered;
        std::optional<ApiDefinition> adHoc; // a plugin's own request instead of the menu's
    };
    // Runs a request; first the one it needs when a variable that one fills is missing or
    // expired (`chain` guards against loops). `then` follows its answer; `quiet`: no document.
    // `sink`: problems go there instead of error windows.
    void runChain(const QString &id, const QMap<QString, QString> &values, QObject *target, QStringList chain,
                  std::function<void(bool)> then, bool quiet, std::shared_ptr<Sink> sink = {});
    void runNow(const QString &id, const QMap<QString, QString> &values, QObject *target, std::function<void(bool)> then, bool quiet,
                std::shared_ptr<Sink> sink = {});
    struct Batch;
    void runNextInBatch();
    void finishBatchItem(bool ok, const QString &error);
    void storeExtracted(const std::vector<Api::Extracted> &values);
    // Imported environments with their secret values.
    bool addEnvironments(const std::vector<ApiEnvironment> &added, const QHash<QString, QString> &secrets, QString *error);
    void prepareManager(class ApiManagerDialog &dialog);
    void authorize(const std::shared_ptr<Call> &call, bool forceNewToken);
    void sendCall(const std::shared_ptr<Call> &call, const QString &accessToken, bool retryOn401);
    void failed(const QString &title, const QString &text, const QString &details = {});

    ApiStore *m_store;
    QString m_environmentsFile;
    ApiSecrets *m_secrets;
    bool m_environmentsLoaded = false;
    ApiEnvironments m_environments;
    QString m_environmentsError;
    QWidget *m_parent;
    QMenu *m_menu;
    ApiClient *m_client;
    ApiOAuth *m_oauth;
    std::unique_ptr<ApiTrustStore> m_trust;
    std::unique_ptr<ApiHistory> m_history;
    std::function<ApiCallController *()> m_currentCall;
    std::vector<ApiVariable> m_session;
    ProgressCenter *m_progress = nullptr;
    QHash<QString, QMap<QString, QString>> m_lastValues; // per API, for the next call
    std::shared_ptr<Batch> m_batch; // the group that runs
};

} // namespace wplus
