#include "ApiActions.h"

#include "ApiAuth.h"
#include "ApiConnection.h"
#include "ApiDialogs.h"
#include "ApiExtract.h"
#include "ApiHistory.h"
#include "DocumentPage.h"
#include "ApiEnvironmentDialogs.h"
#include "ApiSecrets.h"
#include "ProgressCenter.h"

#include <QAction>
#include <QFileInfo>
#include <QActionGroup>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QWidget>

namespace wplus {

ApiActions::ApiActions(ApiStore *store, QString environmentsFile, ApiSecrets *secrets, QMenuBar *menuBar, QAction *before,
                       QWidget *parent)
    : QObject(parent)
    , m_store(store)
    , m_environmentsFile(std::move(environmentsFile))
    , m_secrets(secrets)
    , m_parent(parent)
    , m_menu(new QMenu(tr("AP&I"), parent))
    , m_client(new ApiClient(this))
    , m_oauth(new ApiOAuth(m_client, this))
    , m_trust(std::make_unique<ApiTrustStore>(QFileInfo(m_environmentsFile).absolutePath()
                                              + QStringLiteral("/api-trusted-certificates.json")))
    , m_history(std::make_unique<ApiHistory>(QFileInfo(m_environmentsFile).absolutePath() + QStringLiteral("/api-history")))
{
    m_menu->setObjectName(QStringLiteral("apiMenu"));
    menuBar->insertMenu(before, m_menu);
    connect(m_menu, &QMenu::aboutToShow, this, &ApiActions::fillMenu);
    // At start only this entry: the API file is read when the menu opens (fast start).
    QAction *manage = m_menu->addAction(tr("&Manage APIs..."), this, &ApiActions::manage);
    manage->setObjectName(QStringLiteral("manageApis"));
}

ApiActions::~ApiActions() = default;

void ApiActions::newFromCurl()
{
    CurlImportDialog curl(m_parent);
    if (curl.exec() != QDialog::Accepted)
        return;
    // The new request opens in the manager, to name it, sort it into a group and save it.
    ApiManagerDialog dialog(m_store, m_parent, m_secrets);
    prepareManager(dialog);
    dialog.addDefinition(curl.definition(), curl.warnings());
    dialog.exec();
}

void ApiActions::fillMenu()
{
    // clear() keeps submenus (children of the menu): delete them, with everything below.
    for (QMenu *sub : m_menu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly))
        delete sub;
    m_menu->clear();
    QAction *manage = m_menu->addAction(tr("&Manage APIs..."), this, &ApiActions::manage);
    manage->setObjectName(QStringLiteral("manageApis"));
    QAction *curl = m_menu->addAction(tr("New from c&URL..."), this, &ApiActions::newFromCurl);
    curl->setObjectName(QStringLiteral("newFromCurl"));
    addEnvironmentMenu();
    // Only in a call document.
    ApiCallController *current = m_currentCall ? m_currentCall() : nullptr;
    QAction *details = m_menu->addAction(tr("Call &Details"), this, [this] {
        if (ApiCallController *call = m_currentCall ? m_currentCall() : nullptr)
            call->page()->setCurrentPart(QStringLiteral("details"));
    });
    details->setObjectName(QStringLiteral("apiCallDetails"));
    details->setEnabled(current != nullptr);
    QAction *history = m_menu->addAction(tr("&History..."), this, &ApiActions::showHistory);
    history->setObjectName(QStringLiteral("apiHistory"));
    history->setEnabled(current != nullptr);
    if (const QStringList problems = m_store->problems(); !problems.isEmpty()) {
        QAction *broken = m_menu->addAction(tr("%n API file(s) could not be read", nullptr, int(problems.size())));
        broken->setObjectName(QStringLiteral("apiProblems"));
        broken->setToolTip(problems.join(QLatin1Char('\n')));
        broken->setEnabled(false);
    }
    const std::vector<ApiNode> &roots = m_store->roots();
    if (roots.empty())
        return;
    m_menu->addSeparator();
    addNodes(m_menu, roots);
}

void ApiActions::addNodes(QMenu *menu, const std::vector<ApiNode> &nodes)
{
    for (const ApiNode &node : nodes) {
        QString text = node.name();
        text.replace(QLatin1Char('&'), QStringLiteral("&&"));
        if (node.group) { // a group: a submenu, as deep as the tree
            QMenu *sub = menu->addMenu(text);
            sub->setObjectName(QStringLiteral("apiGroup:") + node.id());
            // All its requests one after another.
            if (const int count = int(requestsOf(node).size()); count > 1) {
                QAction *all = sub->addAction(tr("Run &All (%n)", nullptr, count));
                all->setObjectName(QStringLiteral("apiRunGroup:") + node.id());
                connect(all, &QAction::triggered, this, [this, id = node.id()] { runGroup(id); });
                sub->addSeparator();
            }
            addNodes(sub, node.children);
            if (node.children.empty())
                sub->addAction(tr("(empty)"))->setEnabled(false);
            continue;
        }
        QAction *action = menu->addAction(QStringLiteral("%1   %2").arg(text, node.api.method));
        action->setObjectName(QStringLiteral("api:") + node.id());
        action->setToolTip(node.api.url);
        connect(action, &QAction::triggered, this, [this, id = node.id()] { run(id); });
    }
}

void ApiActions::prepareManager(ApiManagerDialog &dialog)
{
    dialog.setTrustStore(m_trust.get());
    dialog.setEnvironmentImporter([this](const std::vector<ApiEnvironment> &added, const QHash<QString, QString> &secrets, QString *error) {
        return addEnvironments(added, secrets, error);
    });
}

bool ApiActions::addEnvironments(const std::vector<ApiEnvironment> &added, const QHash<QString, QString> &secrets, QString *error)
{
    if (!secrets.isEmpty()) {
        SecretStore *store = m_secrets ? m_secrets->open(m_parent) : nullptr;
        if (!store) {
            if (error)
                *error = m_secrets ? m_secrets->lastError() : tr("no secret storage");
            return false;
        }
        for (auto it = secrets.cbegin(); it != secrets.cend(); ++it) {
            if (!store->write(it.key(), it.value())) {
                if (error)
                    *error = store->lastError();
                return false;
            }
        }
    }
    ApiEnvironments all = environments();
    all.environments.insert(all.environments.end(), added.begin(), added.end());
    return setEnvironments(all, error);
}

void ApiActions::manage()
{
    ApiManagerDialog dialog(m_store, m_parent, m_secrets);
    prepareManager(dialog);
    dialog.exec();
}

const ApiEnvironments &ApiActions::environments()
{
    if (!m_environmentsLoaded) {
        m_environmentsLoaded = true;
        m_environments = ApiEnvironments::load(m_environmentsFile, &m_environmentsError);
    }
    return m_environments;
}

bool ApiActions::setEnvironments(const ApiEnvironments &environments, QString *error)
{
    m_environmentsLoaded = true;
    const bool activeChanged = m_environments.activeId != environments.activeId
                               || activeEnvironmentName() != (environments.active() ? environments.active()->name : QString());
    m_environments = environments;
    m_environmentsError.clear();
    const bool ok = m_environments.save(m_environmentsFile, error);
    if (activeChanged)
        emit environmentChanged();
    return ok;
}

void ApiActions::setActiveEnvironment(const QString &id)
{
    ApiEnvironments copy = environments();
    copy.activeId = copy.find(id) ? id : QString();
    if (copy.activeId == m_environments.activeId)
        return;
    QString error;
    if (!setEnvironments(copy, &error))
        failed(tr("Environment"), tr("The environments could not be saved: %1").arg(error));
}

QString ApiActions::activeEnvironmentName()
{
    const ApiEnvironment *active = environments().active();
    return active ? active->name : QString();
}

void ApiActions::manageEnvironments()
{
    ApiEnvironmentsDialog dialog(environments(), m_secrets, m_parent);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!setEnvironments(dialog.environments(), &error))
        failed(tr("Environment"), tr("The environments could not be saved: %1").arg(error));
}

void ApiActions::addEnvironmentMenu()
{
    QMenu *menu = m_menu->addMenu(tr("&Environment"));
    menu->setObjectName(QStringLiteral("apiEnvironmentMenu"));
    auto *group = new QActionGroup(menu);
    const ApiEnvironments &all = environments();
    const auto add = [&](const QString &text, const QString &id) {
        QString label = text;
        QAction *action = menu->addAction(label.replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setObjectName(QStringLiteral("apiEnvironment:") + id);
        action->setCheckable(true);
        action->setChecked(all.activeId == id);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, id] { setActiveEnvironment(id); });
    };
    add(tr("(None)"), QString());
    for (const ApiEnvironment &e : all.environments)
        add(e.name, e.id);
    if (!m_environmentsError.isEmpty()) {
        QAction *broken = menu->addAction(tr("api-environments.json could not be read"));
        broken->setToolTip(m_environmentsError);
        broken->setEnabled(false);
    }
    menu->addSeparator();
    QAction *manage = menu->addAction(tr("&Manage Environments..."), this, &ApiActions::manageEnvironments);
    manage->setObjectName(QStringLiteral("manageEnvironments"));
    // The secret storage: its kind is chosen in the preferences.
    menu->addSeparator();
    const bool vault = m_secrets && m_secrets->kind() == ApiSecrets::Kind::Vault;
    QAction *change = menu->addAction(tr("Change Master &Password..."), this, [this] {
        if (!m_secrets->changeMasterPassword(m_parent) && !m_secrets->lastError().isEmpty())
            failed(tr("Master Password"), m_secrets->lastError());
    });
    change->setObjectName(QStringLiteral("changeMasterPassword"));
    change->setEnabled(vault);
    QAction *lock = menu->addAction(tr("&Lock Secrets"), this, [this] { m_secrets->lock(); });
    lock->setObjectName(QStringLiteral("lockSecrets"));
    lock->setEnabled(vault && m_secrets->isVaultUnlocked());
}

void ApiActions::failed(const QString &title, const QString &text, const QString &details)
{
    auto *box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, m_parent);
    box->setObjectName(QStringLiteral("apiErrorBox"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    if (!details.isEmpty())
        box->setInformativeText(details);
    box->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->open();
}

QString ApiActions::summary(const ApiDefinition &definition, const QMap<QString, QString> &values)
{
    QStringList parts;
    for (const ApiParameter &p : definition.parameters) {
        const QString value = values.value(p.name);
        if (!value.isEmpty())
            parts << QStringLiteral("%1=%2").arg(p.name, value.size() > 30 ? value.left(30) + QChar(0x2026) : value);
    }
    return parts.join(QStringLiteral(", "));
}

void ApiActions::run(const QString &id)
{
    const ApiDefinition *api = m_store->find(id);
    if (!api)
        return;
    if (api->parameters.empty()) {
        runWith(id, {});
        return;
    }
    // Not modal for the event loop: the window stays responsive (and tests can fill it in).
    auto *dialog = new ApiParametersDialog(*api, m_lastValues.value(id), m_parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, id] {
        const QMap<QString, QString> values = dialog->values();
        m_lastValues.insert(id, values);
        runWith(id, values);
    });
    dialog->open();
}

// One request on its way: what is sent, and how it authenticates.
struct ApiActions::Call
{
    ApiDefinition api; // as defined (no secrets): for the response document
    ApiRequest request; // without the authentication
    ApiAuth auth;       // filled in (secrets, variables)
    QString owner;      // the node the authentication comes from
    QString summary;
    QMap<QString, QString> values;
    QString environment;
    SecretStore *secrets = nullptr;
    QPointer<ProgressTask> task;
    QPointer<QObject> target;
    std::function<void(bool)> then; // after the answer (true: it was taken)
    bool quiet = false;              // a request run first: no document
    std::shared_ptr<Sink> sink;      // a group run or a plugin: no error window
};

// A group that runs.
struct ApiActions::Batch
{
    QString groupId;
    std::vector<QString> ids;
    int current = -1;     // the request running now
    bool itemDone = true; // its result was reported (a later report of the same one is ignored)
    bool stopped = false;
    std::optional<ApiCall> lastCall; // the record of the last answer (also of a request run first)
    QPointer<ProgressTask> task;
};

void ApiActions::runQuietly(const QString &id, const QMap<QString, QString> &values, std::function<void(const QuietResult &)> done,
                            std::optional<ApiDefinition> adHoc)
{
    // `done` once: the last answer (a request run first answers too), or the first problem.
    struct State
    {
        std::function<void(const QuietResult &)> done;
        std::optional<ApiCall> last;
        bool finished = false;
    };
    auto state = std::make_shared<State>();
    state->done = std::move(done);
    const auto finish = [state](const QuietResult &result) {
        if (state->finished)
            return;
        state->finished = true;
        state->done(result);
    };
    auto sink = std::make_shared<Sink>();
    sink->adHoc = std::move(adHoc);
    sink->problem = [finish](const QString &text) { finish({text, std::nullopt}); };
    sink->answered = [state](const ApiCall &record) { state->last = record; };
    const QString requestId = sink->adHoc ? sink->adHoc->id : id;
    runChain(requestId, values, nullptr, {},
             [state, finish, requestId](bool) {
                 if (state->last && state->last->apiId != requestId) // the request run first failed
                     finish({tr("%1 (run first): %2")
                                 .arg(state->last->apiName, state->last->error.isEmpty() ? state->last->statusSummary() : state->last->error),
                             state->last});
                 else if (state->last)
                     finish({QString(), state->last});
                 else
                     finish({tr("No answer."), std::nullopt});
             },
             true, sink);
}

void ApiActions::runWith(const QString &id, const QMap<QString, QString> &values, QObject *target)
{
    runChain(id, values, target, {}, {}, false);
}

// ---------------------------------------------------------------- running a group

std::vector<const ApiNode *> ApiActions::requestsOf(const ApiNode &group)
{
    std::vector<const ApiNode *> out;
    for (const ApiNode &child : group.children) {
        if (child.group) {
            const std::vector<const ApiNode *> inner = requestsOf(child);
            out.insert(out.end(), inner.begin(), inner.end());
        } else {
            out.push_back(&child);
        }
    }
    return out;
}

const ApiNode *ApiActions::findGroup(const QString &id) const
{
    std::function<const ApiNode *(const std::vector<ApiNode> &)> search = [&](const std::vector<ApiNode> &nodes) -> const ApiNode * {
        for (const ApiNode &node : nodes) {
            if (!node.group)
                continue;
            if (node.id() == id)
                return &node;
            if (const ApiNode *inner = search(node.children))
                return inner;
        }
        return nullptr;
    };
    return search(m_store->roots());
}

void ApiActions::runGroup(const QString &groupId)
{
    if (m_batch)
        return; // one run at a time
    const ApiNode *group = findGroup(groupId);
    if (!group)
        return;
    auto batch = std::make_shared<Batch>();
    batch->groupId = groupId;
    QStringList names;
    for (const ApiNode *node : requestsOf(*group)) {
        batch->ids.push_back(node->id());
        names << QStringLiteral("%1   %2").arg(node->name(), node->api.method);
    }
    if (batch->ids.empty())
        return;
    if (m_progress) {
        batch->task = m_progress->begin(tr("API: %1").arg(group->name()));
        batch->task->setRange(qint64(batch->ids.size()));
    }
    m_batch = batch;
    emit groupRunStarted(groupId, group->name(), names);
    runNextInBatch();
}

void ApiActions::stopGroupRun()
{
    if (m_batch)
        m_batch->stopped = true; // after the request that runs now
}

void ApiActions::runNextInBatch()
{
    const std::shared_ptr<Batch> batch = m_batch;
    if (!batch)
        return;
    while (true) {
        const int next = batch->current + 1;
        if (batch->stopped || next >= int(batch->ids.size())) {
            if (batch->task) {
                if (batch->stopped)
                    batch->task->fail(tr("Stopped"));
                else
                    batch->task->finish();
            }
            m_batch.reset();
            emit groupRunFinished(batch->stopped);
            return;
        }
        batch->current = next;
        if (batch->task)
            batch->task->setValue(next);
        const QString id = batch->ids[size_t(next)];
        const ApiDefinition *api = m_store->find(id);
        if (!api) {
            emit groupRunResult(next, false, true, tr("The request no longer exists."), std::nullopt);
            continue;
        }
        // The values used last, else the defaults; a required one without a value: skipped.
        QMap<QString, QString> values = m_lastValues.value(id);
        QStringList missing;
        for (const ApiParameter &p : api->parameters) {
            if (values.value(p.name).isEmpty() && !p.defaultValue.isEmpty())
                values.insert(p.name, p.defaultValue);
            if (p.required && values.value(p.name).isEmpty())
                missing << p.name;
        }
        if (!missing.isEmpty()) {
            emit groupRunResult(next, false, true, tr("Parameters without a value: %1 (run it once from the menu)").arg(missing.join(QStringLiteral(", "))),
                                std::nullopt);
            continue;
        }
        batch->itemDone = false;
        batch->lastCall.reset();
        QPointer<ApiActions> self(this);
        auto sink = std::make_shared<Sink>();
        sink->problem = [self](const QString &text) {
            if (self)
                self->finishBatchItem(false, text);
        };
        sink->answered = [self](const ApiCall &record) {
            if (self && self->m_batch)
                self->m_batch->lastCall = record;
        };
        runChain(id, values, nullptr, {},
                 [self](bool ok) {
                     if (self)
                         self->finishBatchItem(ok, {});
                 },
                 true, sink);
        return; // goes on when its answer is there
    }
}

void ApiActions::finishBatchItem(bool ok, const QString &error)
{
    const std::shared_ptr<Batch> batch = m_batch;
    if (!batch || batch->itemDone)
        return;
    batch->itemDone = true;
    QString text = error;
    if (text.isEmpty() && batch->lastCall) {
        const ApiCall &call = *batch->lastCall;
        text = !call.error.isEmpty() ? call.error : call.summary;
        if (call.apiId != batch->ids[size_t(batch->current)]) // the request run first answered
            text = tr("%1 (run first): %2").arg(call.apiName, call.error.isEmpty() ? call.statusSummary() : call.error);
    }
    emit groupRunResult(batch->current, ok, false, text, batch->lastCall);
    // On with the next one after this call's stack has unwound.
    QMetaObject::invokeMethod(this, &ApiActions::runNextInBatch, Qt::QueuedConnection);
}

void ApiActions::runChain(const QString &id, const QMap<QString, QString> &values, QObject *target, QStringList chain,
                          std::function<void(bool)> then, bool quiet, std::shared_ptr<Sink> sink)
{
    // In a group run a problem is one of its results, not a window.
    const auto fail = [this, sink](const QString &title, const QString &text, const QString &details = {}) {
        if (sink)
            sink->problem(details.isEmpty() ? text : text + QStringLiteral(" ") + details);
        else
            failed(title, text, details);
    };
    if (sink && sink->adHoc) {
        runNow(id, values, target, then, quiet, sink); // no groups, nothing to run first
        return;
    }
    const ApiDefinition *found = m_store->find(id);
    if (!found)
        return;
    if (!found->needs.isEmpty()) {
        const ApiDefinition *first = m_store->find(found->needs);
        chain << id;
        if (!first) {
            fail(tr("API Request Failed"), tr("%1: the request to run first no longer exists.").arg(found->name));
            return;
        }
        if (chain.contains(first->id) || chain.size() > 8) {
            QStringList names;
            for (const QString &step : chain + QStringList{first->id})
                names << (m_store->find(step) ? m_store->find(step)->name : step);
            fail(tr("API Request Failed"), tr("The requests to run first form a loop: %1").arg(names.join(QStringLiteral(" → "))));
            return;
        }
        // Does this request use a variable the other one fills, and is it missing or expired?
        ApiDefinition withAuth = *found;
        withAuth.auth = Api::effectiveAuth(withAuth, m_store->groupsOf(id));
        const QStringList used = Api::variableNames(withAuth);
        const std::vector<ApiVariableLayer> layers = Api::layersFor(m_store->groupsOf(id), environments(), &m_session);
        const QDateTime time = now();
        bool stale = false;
        for (const QString &name : Api::producedVariables(*first))
            stale = stale || (used.contains(name) && Api::isStale(layers, name, m_secrets ? m_secrets->current() : nullptr, time));
        if (stale) {
            QPointer<ApiActions> self(this);
            QPointer<QObject> guard(target);
            const bool hadTarget = target != nullptr;
            emit statusMessage(tr("%1 runs first (for %2).").arg(first->name, found->name));
            runChain(first->id, m_lastValues.value(first->id), nullptr, chain,
                     [self, id, values, guard, hadTarget, then, quiet, sink](bool ok) {
                         if (!self)
                             return;
                         if (!ok || (hadTarget && !guard)) {
                             if (then)
                                 then(false);
                             return;
                         }
                         self->runNow(id, values, guard, then, quiet, sink);
                     },
                     true, sink);
            return;
        }
    }
    runNow(id, values, target, then, quiet, sink);
}

void ApiActions::runNow(const QString &id, const QMap<QString, QString> &values, QObject *target, std::function<void(bool)> then,
                        bool quiet, std::shared_ptr<Sink> sink)
{
    const auto fail = [this, sink](const QString &title, const QString &text, const QString &details = {}) {
        if (sink)
            sink->problem(details.isEmpty() ? text : text + QStringLiteral(" ") + details);
        else
            failed(title, text, details);
    };
    const bool adHoc = sink && sink->adHoc;
    const ApiDefinition *found = adHoc ? &*sink->adHoc : m_store->find(id);
    if (!found) {
        if (sink)
            sink->problem(tr("The request no longer exists."));
        return;
    }
    ApiDefinition api = *found;
    const std::vector<const ApiNode *> groups = adHoc ? std::vector<const ApiNode *>{} : m_store->groupsOf(id);
    // The authentication: the request's own or its nearest group's.
    QString owner;
    api.auth = Api::effectiveAuth(api, groups, &owner);
    // {{variables}}: this session's, the request's groups, the active environment, the global ones.
    const std::vector<ApiVariableLayer> layers = Api::layersFor(groups, environments(), &m_session);
    // How it travels: certificates of the request or its groups, the proxy of the
    // active environment (or the global one).
    QString clientOwner;
    const ApiConnection connection = Api::effectiveConnection(api, groups, &clientOwner);
    QString proxyOwner;
    const ApiProxy proxy = environments().effectiveProxy(&proxyOwner);
    const bool proxyPassword = proxy.passwordStored && (proxy.kind == ApiProxy::Kind::Http || proxy.kind == ApiProxy::Kind::Socks5);
    SecretStore *secrets = m_secrets ? m_secrets->current() : nullptr;
    const bool needsStore = Api::usesSecrets(api, layers) || !api.auth.storedSecrets.isEmpty()
                            || api.auth.kind == ApiAuth::Kind::OAuth2 // OAuth2: the token cache
                            || connection.passwordStored || proxyPassword;
    if (m_secrets && needsStore) {
        secrets = m_secrets->open(m_parent);
        if (!secrets) {
            fail(tr("API Request Failed"), tr("%1: the secret variables cannot be read.").arg(api.name), m_secrets->lastError());
            return;
        }
    }
    QStringList missingSecrets;
    const auto readSecret = [&](const QString &key, const QString &label) {
        const std::optional<QString> value = secrets && secrets->isOpen() ? secrets->read(key) : std::nullopt;
        if (!value)
            missingSecrets << label;
        return value.value_or(QString());
    };
    const QString clientPassword = connection.passwordStored ? readSecret(Api::clientPasswordKey(clientOwner), tr("certificate password"))
                                                             : QString();
    const QString proxySecret = proxyPassword ? readSecret(Api::proxyPasswordKey(proxyOwner), tr("proxy password")) : QString();
    if (!Api::fillAuthSecrets(api.auth, owner, secrets, &missingSecrets) || !missingSecrets.isEmpty()) {
        fail(tr("API Request Failed"),
               tr("%1: stored secret values are missing: %2").arg(api.name, missingSecrets.join(QStringLiteral(", "))),
               tr("Enter them again under API → Manage APIs (Authorization, Connection) or Manage Environments (proxy)."));
        return;
    }
    const Api::Resolved resolved = Api::resolve(api, layers, secrets);
    if (!resolved.missing.isEmpty()) {
        const QString environment = activeEnvironmentName();
        fail(tr("API Request Failed"),
               tr("%1: these variables have no value: %2").arg(api.name, resolved.missing.join(QStringLiteral(", "))),
               environment.isEmpty() ? tr("No environment is active (API → Environment).")
                                     : tr("Active environment: %1").arg(environment));
        return;
    }
    auto call = std::make_shared<Call>();
    call->api = *found;
    call->request = Api::build(resolved.definition, values);
    if (!call->request.error.isEmpty()) {
        fail(tr("API Request Failed"), tr("%1: %2").arg(api.name, call->request.error));
        return;
    }
    call->request.secrets = resolved.secretValues;
    call->request.placeholders = resolved.secretNames;
    call->request.trustFirstCertificate = connection.certificates == ApiConnection::Certificates::TrustFirst;
    if (call->request.trustFirstCertificate)
        call->request.pinnedCertificate = m_trust->fingerprint(Api::endpointOf(call->request.url));
    call->request.clientCertificate = connection.clientCertificate;
    call->request.clientKey = connection.clientKey;
    call->request.clientPassword = clientPassword;
    call->request.proxy = proxy;
    call->request.proxyPassword = proxySecret;
    for (const QString &secret : {clientPassword, proxySecret})
        if (!secret.isEmpty())
            call->request.secrets << secret;
    m_oauth->setProxy(proxy, proxySecret);
    call->auth = resolved.definition.auth;
    for (const QString &field : call->auth.usedSecrets()) {
        if (const QString value = call->auth.secret(field); !value.isEmpty() && !call->request.secrets.contains(value)) {
            call->request.secrets << value;
            call->request.placeholders.insert(value, QStringLiteral("{{auth.%1}}").arg(field));
        }
    }
    call->owner = owner;
    call->summary = summary(api, values);
    call->values = values;
    call->environment = activeEnvironmentName();
    call->target = target;
    call->then = std::move(then);
    call->quiet = quiet;
    call->sink = sink;
    call->secrets = secrets;
    call->task = m_progress ? m_progress->begin(tr("API: %1").arg(api.name)) : nullptr;
    if (call->task)
        call->task->setRange(0); // busy: the size of the answer is not known
    authorize(call, false);
}

void ApiActions::authorize(const std::shared_ptr<Call> &call, bool forceNewToken)
{
    if (call->auth.kind != ApiAuth::Kind::OAuth2) {
        sendCall(call, {}, false);
        return;
    }
    QPointer<ApiActions> self(this);
    m_oauth->token(call->auth, call->owner, call->secrets,
                   [self, call](const ApiOAuth::Result &result) {
                       if (!self)
                           return;
                       if (!result.error.isEmpty()) {
                           if (call->task)
                               call->task->fail(result.error);
                           if (call->sink)
                               call->sink->problem(tr("%1: no OAuth 2.0 token.").arg(call->api.name) + QStringLiteral(" ") + result.error);
                           else
                               self->failed(tr("API Request Failed"), tr("%1: no OAuth 2.0 token.").arg(call->api.name),
                                            result.error);
                           if (call->then)
                               call->then(false);
                           return;
                       }
                       // A cached token the server refuses (401) is replaced once.
                       self->sendCall(call, result.accessToken, result.fromCache);
                   },
                   forceNewToken);
}

void ApiActions::sendCall(const std::shared_ptr<Call> &call, const QString &accessToken, bool retryOn401)
{
    ApiRequest request = call->request;
    for (const QString &secret : Api::applyAuth(request, call->auth, accessToken)) {
        if (!request.secrets.contains(secret))
            request.secrets << secret;
        // Placeholders for the call document: the token, Basic credentials, a key.
        if (!request.placeholders.contains(secret))
            request.placeholders.insert(secret, secret == accessToken                 ? QStringLiteral("{{auth.accessToken}}")
                                                : call->auth.kind == ApiAuth::Kind::Basic ? QStringLiteral("{{auth.basic}}")
                                                                                          : QStringLiteral("{{auth.keyValue}}"));
    }
    QPointer<ApiActions> self(this);
    m_client->send(request, call->api.timeoutSeconds, [self, call, request, retryOn401](const ApiResponse &response) {
        if (!self)
            return;
        if (response.status == 401 && retryOn401) {
            self->authorize(call, true);
            return;
        }
        // A certificate accepted for the first time is remembered (trust on first use).
        if (response.certificateNewlyTrusted && !response.certificateFingerprint.isEmpty()) {
            QString error;
            if (!self->m_trust->remember(Api::endpointOf(request.url), response.certificateFingerprint, &error))
                qWarning("w+: the accepted certificate could not be remembered: %s", qPrintable(error));
        }
        if (call->task) {
            if (response.ok)
                call->task->finish();
            else
                call->task->fail(response.error);
        }
        // Every answer goes to the history (secrets as placeholders).
        const ApiCall record = ApiCall::make(call->api, request, response, call->summary, call->values, call->environment);
        if (response.status > 0)
            self->m_history->add(record);
        if (call->sink && call->sink->answered)
            call->sink->answered(record);
        if (response.ok) {
            // Values for the requests after it.
            if (const ApiDefinition *defined = self->m_store->find(call->api.id); defined && !defined->extracts.empty()) {
                QStringList problems;
                const std::vector<Api::Extracted> values = Api::extract(defined->extracts, response, self->now(), &problems);
                self->storeExtracted(values);
                QStringList names;
                for (const Api::Extracted &value : values)
                    names << QStringLiteral("{{%1}}").arg(value.rule.variable);
                if (!names.isEmpty())
                    emit self->statusMessage(tr("%1: taken over: %2").arg(call->api.name, names.join(QStringLiteral(", "))));
                if (!problems.isEmpty())
                    emit self->statusMessage(problems.join(QStringLiteral(" ")));
            }
            if (call->quiet)
                emit self->statusMessage(tr("%1: %2").arg(call->api.name, record.statusSummary()));
            else {
                emit self->responseReady(call->api, response, call->summary);
                emit self->callFinished(record, request, call->target);
            }
            if (call->then)
                call->then(true);
            return;
        }
        if (call->then)
            call->then(false);
        if (call->sink)
            return; // the group run lists it, the plugin has it
        // An info window with the error and a diagnosis; it does not block the window.
        auto *box = new QMessageBox(QMessageBox::Warning, tr("API Request Failed"),
                                    tr("%1: %2").arg(call->api.name, ApiClient::masked(response.error, request.secrets)),
                                    QMessageBox::Ok, self->m_parent);
        box->setObjectName(QStringLiteral("apiErrorBox"));
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setInformativeText(QStringLiteral("%1 %2\n\n%3")
                                    .arg(request.method, ApiClient::masked(request.url, request.secrets),
                                         ApiClient::hint(request, response)));
        box->setDetailedText(ApiClient::diagnosis(request, response));
        box->setTextInteractionFlags(Qt::TextSelectableByMouse);
        box->open();
    });
}

void ApiActions::sendEdited(const ApiCall &base, ApiRequest request, QObject *target)
{
    const ApiDefinition *found = m_store->find(base.apiId);
    ApiDefinition api;
    if (found) {
        api = *found;
    } else { // the API was deleted meanwhile: what the call knows
        api.id = base.apiId;
        api.name = base.apiName;
    }
    // {{variables}} typed into the parts (not placeholders of this call) are resolved.
    ApiDefinition typed;
    typed.method = request.method;
    typed.url = request.url;
    for (const auto &[name, value] : request.headers)
        typed.headers.emplace_back(QString::fromUtf8(name), QString::fromUtf8(value));
    typed.body = QString::fromUtf8(request.body);
    const bool textBody = QString::fromUtf8(request.body).toUtf8() == request.body;
    const std::vector<ApiVariableLayer> layers = Api::layersFor(m_store->groupsOf(base.apiId), environments(), &m_session);
    SecretStore *secrets = m_secrets ? m_secrets->current() : nullptr;
    if (m_secrets && Api::usesSecrets(typed, layers)) {
        secrets = m_secrets->open(m_parent);
        if (!secrets) {
            failed(tr("API Request Failed"), tr("%1: the secret variables cannot be read.").arg(api.name), m_secrets->lastError());
            return;
        }
    }
    const Api::Resolved resolved = Api::resolve(typed, layers, secrets);
    if (!resolved.missing.isEmpty()) {
        failed(tr("API Request Failed"),
               tr("%1: these variables have no value: %2").arg(api.name, resolved.missing.join(QStringLiteral(", "))));
        return;
    }
    request.url = resolved.definition.url;
    request.headers.clear();
    for (const auto &[name, value] : resolved.definition.headers)
        request.headers.emplace_back(name.toUtf8(), value.toUtf8());
    if (textBody)
        request.body = resolved.definition.body.toUtf8();
    for (const QString &secret : resolved.secretValues) {
        if (!request.secrets.contains(secret))
            request.secrets << secret;
        request.placeholders.insert(secret, resolved.secretNames.value(secret));
    }
    auto call = std::make_shared<Call>();
    call->api = api;
    call->request = request;
    call->auth.kind = ApiAuth::Kind::None; // the headers are as edited
    call->summary = base.summary;
    call->values = base.values;
    call->environment = activeEnvironmentName();
    call->target = target;
    call->secrets = secrets;
    call->task = m_progress ? m_progress->begin(tr("API: %1").arg(api.name)) : nullptr;
    if (call->task)
        call->task->setRange(0);
    sendCall(call, {}, false);
}

void ApiActions::storeExtracted(const std::vector<Api::Extracted> &values)
{
    if (values.empty())
        return;
    ApiEnvironments changed = environments();
    bool environmentsChanged = false;
    for (const Api::Extracted &value : values) {
        const ApiExtract &rule = value.rule;
        if (rule.target == ApiExtract::Target::Session) {
            auto it = std::find_if(m_session.begin(), m_session.end(), [&](const ApiVariable &v) { return v.name == rule.variable; });
            const ApiVariable variable{rule.variable, value.value, rule.secret, value.expires};
            if (it == m_session.end())
                m_session.push_back(variable);
            else
                *it = variable;
            continue;
        }
        // The active environment, or all environments when none is active.
        ApiEnvironment *environment = nullptr;
        if (rule.target == ApiExtract::Target::Environment)
            for (ApiEnvironment &e : changed.environments)
                if (e.id == changed.activeId)
                    environment = &e;
        std::vector<ApiVariable> &variables = environment ? environment->variables : changed.globals;
        const QString prefix = environment ? Api::environmentSecretPrefix(environment->id) : Api::globalSecretPrefix();
        auto it = std::find_if(variables.begin(), variables.end(), [&](const ApiVariable &v) { return v.name == rule.variable; });
        if (it == variables.end()) {
            variables.push_back({rule.variable, {}, false, {}});
            it = variables.end() - 1;
        }
        it->expires = value.expires;
        if (rule.secret) {
            SecretStore *store = m_secrets ? m_secrets->open(m_parent) : nullptr;
            if (!store || !store->write(prefix + rule.variable, value.value)) {
                emit statusMessage(tr("{{%1}} could not be stored: %2")
                                       .arg(rule.variable, store ? store->lastError() : m_secrets ? m_secrets->lastError() : QString()));
                continue;
            }
            it->secret = true;
            it->value.clear();
        } else {
            it->secret = false;
            it->value = value.value;
        }
        environmentsChanged = true;
    }
    if (environmentsChanged) {
        QString error;
        if (!setEnvironments(changed, &error))
            emit statusMessage(tr("The environments could not be saved: %1").arg(error));
    }
}

void ApiActions::showHistory()
{
    ApiCallController *current = m_currentCall ? m_currentCall() : nullptr;
    if (!current)
        return;
    auto *dialog = new ApiHistoryDialog(current->call().apiName, m_history->calls(current->call().apiId), m_parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<ApiCallController> guard(current);
    connect(dialog, &ApiHistoryDialog::openRequested, this, [this](const ApiCall &call) { emit historyOpenRequested(call); });
    connect(dialog, &ApiHistoryDialog::compareRequested, this, [this, guard](const ApiCall &call) {
        if (guard)
            emit historyCompareRequested(call, guard);
    });
    dialog->open();
}

} // namespace wplus
