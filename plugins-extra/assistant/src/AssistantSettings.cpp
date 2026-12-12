#include "AssistantSettings.h"

#include <wplus/PluginApi.h>

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace assistant {

QStringList AssistantSettings::ContextNamesDefault()
{
    return {QStringLiteral("CLAUDE.md"), QStringLiteral("CLAUDE.local.md"), QStringLiteral(".claude/CLAUDE.md"),
            QStringLiteral("AGENTS.md"), QStringLiteral("GEMINI.md")};
}

namespace {

// Claude Code is used when it is installed (the user's subscription, no key needed).
void detectClaudeCode(Provider &provider)
{
    if (provider.kind == ProviderKind::ClaudeCode)
        provider.enabled = !ClaudeCode::program(provider).isEmpty();
}

} // namespace

AssistantSettings AssistantSettings::load(const wplus::PluginHost &host)
{
    AssistantSettings s;
    for (Provider &provider : s.providers)
        detectClaudeCode(provider);
    const QJsonArray stored = QJsonDocument::fromJson(host.value(QStringLiteral("providers")).toString().toUtf8()).array();
    if (!stored.isEmpty()) {
        std::vector<Provider> providers;
        for (const QJsonValue &value : stored) {
            Provider provider = Provider::fromJson(value.toObject());
            if (!provider.id.isEmpty())
                providers.push_back(std::move(provider));
        }
        // Built-in providers added in a later version appear too.
        for (const Provider &builtIn : Provider::defaults())
            if (std::none_of(providers.begin(), providers.end(), [&](const Provider &p) { return p.id == builtIn.id; })) {
                providers.push_back(builtIn);
                detectClaudeCode(providers.back());
            }
        s.providers = std::move(providers);
    }
    s.provider = host.value(QStringLiteral("provider")).toString();
    s.model = host.value(QStringLiteral("model")).toString();
    s.effort = host.value(QStringLiteral("effort")).toString();
    s.systemAddition = host.value(QStringLiteral("systemAddition")).toString();
    s.contextFiles = host.value(QStringLiteral("contextFiles"), true).toBool();
    const QStringList names = host.value(QStringLiteral("contextNames")).toStringList();
    if (!names.isEmpty())
        s.contextNames = names;
    const QString attach = host.value(QStringLiteral("attach"), QStringLiteral("selection")).toString();
    s.attach = attach == QLatin1String("document") ? Attach::Document : attach == QLatin1String("nothing") ? Attach::Nothing : Attach::Selection;
    s.autoCompare = host.value(QStringLiteral("autoCompare"), true).toBool();
    s.maskSecrets = host.value(QStringLiteral("maskSecrets"), true).toBool();
    s.gitProtect = host.value(QStringLiteral("gitProtect"), true).toBool();
    s.cliTools = cliToolsFrom(host.value(QStringLiteral("cliTools"), QStringLiteral("selection")).toString());
    s.secretPatterns = host.value(QStringLiteral("secretPatterns")).toStringList();
    s.maxTokens = std::clamp(host.value(QStringLiteral("maxTokens"), 32000).toInt(), 1024, 128000);
    return s;
}

void AssistantSettings::save(wplus::PluginHost &host) const
{
    QJsonArray stored;
    for (const Provider &provider : providers)
        stored.append(provider.toJson());
    host.setValue(QStringLiteral("providers"), QString::fromUtf8(QJsonDocument(stored).toJson(QJsonDocument::Compact)));
    host.setValue(QStringLiteral("provider"), provider);
    host.setValue(QStringLiteral("model"), model);
    host.setValue(QStringLiteral("effort"), effort);
    host.setValue(QStringLiteral("systemAddition"), systemAddition);
    host.setValue(QStringLiteral("contextFiles"), contextFiles);
    host.setValue(QStringLiteral("contextNames"), contextNames);
    host.setValue(QStringLiteral("attach"), attach == Attach::Document  ? QStringLiteral("document")
                                            : attach == Attach::Nothing ? QStringLiteral("nothing")
                                                                        : QStringLiteral("selection"));
    host.setValue(QStringLiteral("maxTokens"), maxTokens);
    host.setValue(QStringLiteral("autoCompare"), autoCompare);
    host.setValue(QStringLiteral("maskSecrets"), maskSecrets);
    host.setValue(QStringLiteral("gitProtect"), gitProtect);
    host.setValue(QStringLiteral("cliTools"), cliToolsName(cliTools));
    host.setValue(QStringLiteral("secretPatterns"), secretPatterns);
}

const Provider *AssistantSettings::findProvider(const QString &id) const
{
    for (const Provider &p : providers)
        if (p.id == id)
            return &p;
    return nullptr;
}

Provider *AssistantSettings::findProvider(const QString &id)
{
    for (Provider &p : providers)
        if (p.id == id)
            return &p;
    return nullptr;
}

const Provider *AssistantSettings::current() const
{
    if (const Provider *p = findProvider(provider); p && p->enabled)
        return p;
    for (const Provider &p : providers)
        if (p.enabled && !p.models.isEmpty())
            return &p;
    return nullptr;
}

QString AssistantSettings::currentModel() const
{
    const Provider *p = current();
    if (!p)
        return {};
    if (p->id == provider && !model.isEmpty())
        return model;
    return p->models.value(0);
}

} // namespace assistant
