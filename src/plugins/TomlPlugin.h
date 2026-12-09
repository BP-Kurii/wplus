#pragma once

#include <wplus/PluginApi.h>

#include <QObject>

namespace wplus {

// TOML for Language > Convert To. Reading: tables and arrays of tables become
// objects and lists; dates, times, inf and nan become text. Writing: values first, then
// [tables] and [[arrays of tables]]; null values are left out (TOML has none).
class TomlDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("toml"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
};

// The TOML format: [tables] and [[arrays of tables]] are sections of the structure
// tree, keys hold values, arrays and inline tables are lists and objects (folding, block
// highlighting, "server.ports[1]" in the status bar). Checks: duplicate keys and tables,
// invalid values, open strings and brackets.
class TomlFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("toml"); }
    QString formatName() const override { return QStringLiteral("TOML"); }
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kDataConverterExtension))
            return static_cast<DataConverter *>(&m_data);
        return name == QByteArrayView(kCommentSyntaxExtension) ? &m_commentSyntax : nullptr;
    }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    // Keys of the tables with the same name first ([[package]] entries), then of the others.
    CompletionResult complete(const CompletionRequest &request) const override;
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

private:
    TomlDataConverter m_data;
    CommentSyntax m_commentSyntax{QStringLiteral("#"), {}, {}};
};

class TomlPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.toml"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;

    TomlFormat &format() { return m_format; }

private:
    PluginHost *m_host = nullptr;
    TomlFormat m_format;
};

} // namespace wplus
