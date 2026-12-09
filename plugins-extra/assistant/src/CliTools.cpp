#include "CliTools.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace assistant {

QString cliToolsName(CliTools tools)
{
    switch (tools) {
    case CliTools::Off:
        return QStringLiteral("off");
    case CliTools::All:
        return QStringLiteral("all");
    case CliTools::Selection:
        break;
    }
    return QStringLiteral("selection");
}

CliTools cliToolsFrom(const QString &name)
{
    if (name == QLatin1String("off"))
        return CliTools::Off;
    if (name == QLatin1String("all"))
        return CliTools::All;
    return CliTools::Selection;
}

QStringList cliSelection()
{
    // Only reading, plus pointing at a place and waiting: nothing here changes a document or a setting.
    return {QStringLiteral("context"),        QStringLiteral("doc_list"),     QStringLiteral("doc_info"),
            QStringLiteral("doc_outline"),    QStringLiteral("doc_query"),    QStringLiteral("issues_*"),
            QStringLiteral("spell_check"),    QStringLiteral("search_find"),  QStringLiteral("search_files"),
            QStringLiteral("compare_diff"),   QStringLiteral("bytes_read"),   QStringLiteral("re_*"),
            QStringLiteral("point"),          QStringLiteral("wait"),         QStringLiteral("view_languages"),
            QStringLiteral("plugin_list")};
}

QString cliProgram(const QString &applicationFile)
{
    if (applicationFile.isEmpty())
        return {};
#ifdef Q_OS_WIN
    const QFileInfo file(applicationFile);
    const QString console = file.absolutePath() + QStringLiteral("/") + file.completeBaseName() + QStringLiteral(".com");
    if (QFileInfo::exists(console))
        return console;
#endif
    return applicationFile;
}

QString withCliServer(const QString &config, CliTools tools, const QString &program)
{
    if (tools == CliTools::Off || program.isEmpty())
        return config;
    QJsonObject root = QJsonDocument::fromJson(config.toUtf8()).object();
    QJsonObject servers = root.value(QStringLiteral("mcpServers")).toObject();
    QJsonArray args{QStringLiteral("mcp")};
    if (tools == CliTools::Selection)
        args << QStringLiteral("--tools") << cliSelection().join(QLatin1Char(','));
    args << QStringLiteral("--no-start"); // never a second window: only the w+ the plugin runs in
    servers.insert(QStringLiteral("wplus_cli"), QJsonObject{{QStringLiteral("type"), QStringLiteral("stdio")},
                                                            {QStringLiteral("command"), program},
                                                            {QStringLiteral("args"), args}});
    root.insert(QStringLiteral("mcpServers"), servers);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

QString cliInstructions(CliTools tools)
{
    if (tools == CliTools::Off)
        return {};
    QString text = QStringLiteral(
        "\n# w+'s command line tools (mcp__wplus_cli)\n\n"
        "These work on the same w+ the user sees. doc_outline and doc_query (JSONPath for JSON/YAML/TOML, XPath for "
        "XML/HTML) find places in long documents; issues_syntax and issues_spelling are the error lists; search_find and "
        "search_files search open documents (unsaved text) and folders; compare_diff reads a comparison; bytes_read and "
        "the re_* tools (map, strings, entropy, disasm, yara, patches, structure, template) analyse binary files. "
        "Use point to show the user a place with a short note instead of describing where it is; wait waits until "
        "w+ finished analysing after files were opened. Their placeholders for secrets are named «WPLUS_SECRET_n».\n");
    if (tools == CliTools::All)
        text += QStringLiteral(
            "All other commands are there too, and some change documents or settings at once (edit_*, settings_set, "
            "bytes_write, search_replace): for changes the user should review, use edit_document/write_document or propose. "
            "Commands that could lose data ask the user in w+ first.\n");
    return text;
}

} // namespace assistant
