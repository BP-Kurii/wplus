// A language pack for the tests, built like an external plugin against the public
// plugin API only. It shows both ways a plugin adds a language:
// - "Toy": descriptions in its resources (PluginHost::addLanguageDescriptions), with a function
//   reference in commands/; no code at all.
// - "Toy Plus": made by the language engine from a description and kept in a ForwardingFormat
//   that adds a check of its own (a warning for every "TODO").

#include <wplus/PluginApi.h>

#include <QFile>
#include <QObject>

#include <algorithm>
#include <memory>

namespace {

class ToyPlus : public wplus::ForwardingFormat
{
public:
    using ForwardingFormat::ForwardingFormat;

    wplus::StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override
    {
        return withTodos(text, ForwardingFormat::analyze(text, cancelled));
    }
    wplus::StructureTree analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const override
    {
        return withTodos(text, ForwardingFormat::analyzeFile(text, filePath, cancelled));
    }

private:
    static wplus::StructureTree withTodos(QByteArrayView text, wplus::StructureTree tree)
    {
        for (qsizetype at = text.indexOf("TODO"); at >= 0; at = text.indexOf("TODO", at + 4))
            tree.errors.push_back({at, 4, QStringLiteral("Something is left to do"), wplus::SyntaxError::Severity::Warning});
        std::stable_sort(tree.errors.begin(), tree.errors.end(),
                         [](const wplus::SyntaxError &a, const wplus::SyntaxError &b) { return a.offset < b.offset; });
        return tree;
    }
};

} // namespace

class LanguagePackPlugin : public QObject, public wplus::Plugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "languagepack.json")
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.test.languagepack"); }
    QString name() const override { return QStringLiteral("Language Pack"); }
    QString description() const override { return QStringLiteral("A language pack used by the tests."); }

    void initialize(wplus::PluginHost &host) override
    {
        m_host = &host;
        host.addLanguageDescriptions(QStringLiteral(":/test-language-pack/languages"));
        wplus::LanguageEngine *engine = host.languageEngine();
        if (!engine)
            return; // "Programming Languages" is switched off
        QFile file(QStringLiteral(":/test-language-pack/toyplus.json"));
        if (!file.open(QIODevice::ReadOnly))
            return;
        QString error;
        std::unique_ptr<wplus::FormatPlugin> language = engine->createLanguage(file.readAll(), {}, &error);
        if (!language)
            return;
        m_toyPlus = std::make_unique<ToyPlus>(std::move(language));
        host.addFormat(m_toyPlus.get());
    }
    void shutdown() override
    {
        if (m_toyPlus)
            m_host->removeFormat(m_toyPlus.get());
        m_toyPlus.reset();
    }

private:
    wplus::PluginHost *m_host = nullptr;
    std::unique_ptr<ToyPlus> m_toyPlus;
};

#include "LanguagePackPlugin.moc"
