#pragma once

#include "CliTools.h"
#include "Providers.h"

#include <QString>
#include <QStringList>

#include <vector>

namespace wplus {
class PluginHost;
}

namespace assistant {

// What the editor sends with a question.
enum class Attach { Nothing, Selection, Document };

// What the plugin keeps in w+'s settings (PluginHost::value). API keys are secrets
// (PluginHost::secret, "key/<provider id>"), never here.
struct AssistantSettings
{
    std::vector<Provider> providers = Provider::defaults();
    QString provider; // the current one: a provider id
    QString model;    // and its model
    QString effort;   // Claude: empty (the model's default), "low" ... "max"
    QString systemAddition;
    bool contextFiles = true; // CLAUDE.md, AGENTS.md, GEMINI.md
    QStringList contextNames = ContextNamesDefault();
    Attach attach = Attach::Selection;
    int maxTokens = 32000;
    bool autoCompare = true; // a revised version of the text opens as a comparison
    // Passwords, keys and tokens replaced by placeholders before sending (SecretMask).
    bool maskSecrets = true;
    // git tools: nothing in repositories whose own configuration starts programs.
    bool gitProtect = true;
    // w+'s command line as Claude Code's second MCP server.
    CliTools cliTools = CliTools::Selection;
    QStringList secretPatterns; // the user's own (regular expressions)

    static QStringList ContextNamesDefault();
    static AssistantSettings load(const wplus::PluginHost &host);
    void save(wplus::PluginHost &host) const;

    const Provider *findProvider(const QString &id) const;
    Provider *findProvider(const QString &id);
    // The current provider when it can be used, else the first enabled one with a model.
    const Provider *current() const;
    QString currentModel() const;
};

} // namespace assistant
