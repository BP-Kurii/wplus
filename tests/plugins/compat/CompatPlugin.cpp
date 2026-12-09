// A plugin built against a frozen copy of the plugin API (api-1.21/wplus/PluginApi.h),
// never against the current header. tst_plugins loads it with every test run: if
// a change to src/pluginapi breaks plugins of version 1.21, this fails. It reports the sizes
// of the shared structs as it sees them and returns filled structs through a format.
//
// When the API gets a new minor version, this plugin and its header stay as they are.

#include <wplus/PluginApi.h>

#include <QAction>
#include <QObject>

namespace {

class CompatHighlighter : public wplus::SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<wplus::Token> &tokens) const override
    {
        if (!line.isEmpty())
            tokens.push_back({0, 1, wplus::TokenKind::Key, wplus::StyleBold, 0});
    }
};

class CompatFormat : public wplus::FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("compat"); }
    QString formatName() const override { return QStringLiteral("Compat"); }
    int detect(const QString &fileName, QByteArrayView) const override
    {
        return fileName.endsWith(QStringLiteral(".compat")) ? 100 : 0;
    }
    wplus::SyntaxHighlighter *createHighlighter() const override { return new CompatHighlighter; }
    wplus::StructureTree analyze(QByteArrayView text, const std::atomic_bool &) const override
    {
        // Every vector of the tree gets one entry, with values the test checks.
        wplus::StructureTree tree;
        wplus::StructureNode node;
        node.kind = wplus::StructureNode::Kind::Section;
        node.start = 0;
        node.end = text.size();
        node.nameStart = 0;
        node.nameLength = 3;
        tree.nodes.push_back(node);
        tree.errors.push_back({1, 2, QStringLiteral("compat error"), wplus::SyntaxError::Severity::Warning});
        tree.ranges.push_back({0, 2, wplus::TokenKind::Comment, wplus::StyleItalic});
        wplus::Symbol symbol;
        symbol.kind = wplus::Symbol::Kind::Function;
        symbol.name = QStringLiteral("compatSymbol");
        symbol.offset = 4;
        tree.symbols.push_back(symbol);
        wplus::BlockDecoration block;
        block.kind = wplus::BlockDecoration::Kind::Quote;
        block.start = 0;
        block.end = text.size();
        block.background = QColor(1, 2, 3);
        block.padding = 7;
        tree.blocks.push_back(block);
        return tree;
    }
    QString path(const wplus::StructureTree &, int node, const std::function<QByteArray(qint64, qint64)> &) const override
    {
        return QStringLiteral("compat/%1").arg(node);
    }
};

class CompatPlugin : public QObject, public wplus::Plugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "compat.json")
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.test.compat"); }
    QString name() const override { return QStringLiteral("Compat"); }
    QString description() const override { return QStringLiteral("Built against plugin API 1.21."); }

    void initialize(wplus::PluginHost &host) override
    {
        m_host = &host;
        host.addFormat(&m_format);
        connect(host.addMenuAction({QStringLiteral("Compat")}, QStringLiteral("Compat Command"), QStringLiteral("command")),
                &QAction::triggered, this, [this] { m_host->setValue(QStringLiteral("triggered"), true); });
        host.addShortcut(QStringLiteral("shortcut"), QStringLiteral("Compat Shortcut"),
                         QKeySequence(QStringLiteral("Ctrl+Alt+Shift+C")));
        // The sizes of the shared structs, as this plugin was built.
#define WPLUS_COMPAT_SIZE(type) host.setValue(QStringLiteral("sizes/" #type), int(sizeof(wplus::type)))
        WPLUS_COMPAT_SIZE(FilterRange);
        WPLUS_COMPAT_SIZE(Token);
        WPLUS_COMPAT_SIZE(StyledRange);
        WPLUS_COMPAT_SIZE(BlockDecoration);
        WPLUS_COMPAT_SIZE(InlineObject);
        WPLUS_COMPAT_SIZE(LineFormat);
        WPLUS_COMPAT_SIZE(FormatCommand);
        WPLUS_COMPAT_SIZE(FormatRequest);
        WPLUS_COMPAT_SIZE(FormatEdit);
        WPLUS_COMPAT_SIZE(LinkSpan);
        WPLUS_COMPAT_SIZE(LineBreak);
        WPLUS_COMPAT_SIZE(TypingContext);
        WPLUS_COMPAT_SIZE(TypingAction);
        WPLUS_COMPAT_SIZE(CompletionItem);
        WPLUS_COMPAT_SIZE(CompletionRequest);
        WPLUS_COMPAT_SIZE(CompletionResult);
        WPLUS_COMPAT_SIZE(InlineSuggestion);
        WPLUS_COMPAT_SIZE(HoverRequest);
        WPLUS_COMPAT_SIZE(DefinitionTarget);
        WPLUS_COMPAT_SIZE(HoverInfo);
        WPLUS_COMPAT_SIZE(InlayRequest);
        WPLUS_COMPAT_SIZE(InlayHint);
        WPLUS_COMPAT_SIZE(InlineRequest);
        WPLUS_COMPAT_SIZE(StructureNode);
        WPLUS_COMPAT_SIZE(SyntaxError);
        WPLUS_COMPAT_SIZE(Symbol);
        WPLUS_COMPAT_SIZE(StructureTree);
        WPLUS_COMPAT_SIZE(BinaryRegion);
        WPLUS_COMPAT_SIZE(BinaryStructure);
#undef WPLUS_COMPAT_SIZE
    }
    void shutdown() override { m_host->removeFormat(&m_format); }

private:
    wplus::PluginHost *m_host = nullptr;
    CompatFormat m_format;
};

} // namespace

#include "CompatPlugin.moc"
