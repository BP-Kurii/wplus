// Plugins that supply or change grey inline suggestions: the text prediction plugin,
// filters (the BadWord filter keeps hidden words out), suggestions over several lines, plain
// text, and taking only the next word with Ctrl+Right.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/InlineSuggestionProviders.h"
#include "plugins/BadWordFilterPlugin.h"
#include "plugins/TextPredictionPlugin.h"

#include <QSettings>
#include <QtTest>

using namespace wplus;

namespace {

struct FixedProvider : InlineSuggestionProvider
{
    QString answer;
    void suggest(const InlineRequest &, std::function<void(const QString &)> respond) override { respond(answer); }
};

// Answers later, in capitals: a filter that rewrites.
struct UpperFilter : InlineSuggestionFilter
{
    QStringList sources;
    void review(const InlineRequest &, const InlineCandidate &candidate, std::function<void(const QString &)> respond) override
    {
        sources << candidate.source;
        QTimer::singleShot(10, [respond, text = candidate.text] { respond(text.toUpper()); });
    }
};

} // namespace

class TestGhostPlugins : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir.filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    EditorView *open(const QString &name, const QByteArray &text)
    {
        m_window->openFiles({test::writeFile(m_dir, name, text)});
        EditorView *view = m_window->currentEditor();
        view->setSelection(view->document()->size(), view->document()->size());
        view->setFocus();
        return view;
    }
    template <typename T>
    T *plugin(const QString &id)
    {
        for (Plugin *p : m_window->plugins()->activePlugins())
            if (p->id() == id)
                return dynamic_cast<T *>(p);
        return nullptr;
    }
    QByteArray text(EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void prediction()
    {
        const QString letter = "Mit freundlichen Grüßen\nIhr Team\n\nMit freundlichen Grüßen\nIhr Team\n\nDanke und Mit freundlichen Grüßen\n";
        QCOMPARE(TextPredictionPlugin::predict(letter + "Mit ", {}, 2), QStringLiteral("freundlichen Grüßen"));
        QCOMPARE(TextPredictionPlugin::predict(letter + "Mit fr", {}, 2), QStringLiteral("eundlichen"));
        QCOMPARE(TextPredictionPlugin::predict(letter + "Mit fr", QStringLiteral("x"), 2), QString()); // inside a word
        QCOMPARE(TextPredictionPlugin::predict(letter + "Mit ", {}, 4), QString());                    // too rare
        QCOMPARE(TextPredictionPlugin::predict(letter + "Mit  ", {}, 2), QString());                   // two blanks
        QCOMPARE(TextPredictionPlugin::predict(letter + "Ihr ", {}, 2), QStringLiteral("Team"));
        // Unclear: "a" was followed by b and c equally often.
        QCOMPARE(TextPredictionPlugin::predict(QStringLiteral("a b. a c. a b. a c. a "), {}, 1), QString());
        // Not across punctuation: "Team. Danke" is no phrase.
        QCOMPARE(TextPredictionPlugin::predict(QStringLiteral("Team. Danke Team. Danke Team "), {}, 2), QString());
    }

    void plainTextGetsPredictionsAndCtrlRightTakesAWord()
    {
        createWindow();
        EditorView *view = open("brief.txt", "Mit freundlichen Grüßen\nA\n\nMit freundlichen Grüßen\nB\n\n");
        QTest::keyClicks(view, "Mit ");
        QTRY_COMPARE(view->inlineSuggestion(), QStringLiteral("freundlichen Grüßen"));
        QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier); // only the next word
        QVERIFY(text(view).endsWith("Mit freundlichen"));
        QCOMPARE(view->inlineSuggestion(), QStringLiteral(" Grüßen"));
        QTest::keyClick(view, Qt::Key_Tab);
        QVERIFY(text(view).endsWith("Mit freundlichen Grüßen"));
        QVERIFY(view->document()->undo() >= 0); // each part one step
        QVERIFY(text(view).endsWith("Mit freundlichen"));

        // Switched off for Markdown: none there.
        auto *prediction = plugin<TextPredictionPlugin>("org.wplus.textprediction");
        QVERIFY(prediction);
        prediction->setOptions({false, false, 2});
        EditorView *markdown = open("notes.md", "Mit freundlichen Grüßen\n\nMit freundlichen Grüßen\n\n");
        QTest::keyClicks(markdown, "Mit ");
        QTest::qWait(200);
        QCOMPARE(markdown->inlineSuggestion(), QString());
        prediction->setOptions({});
    }

    // The BadWord filter: a suggestion with a hidden word is never shown (Tab would insert it).
    void hiddenWordsStayOutOfSuggestions()
    {
        createWindow();
        auto *badWord = plugin<BadWordFilterPlugin>("org.wplus.badwordfilter");
        QVERIFY(badWord);
        BadWordFilterPlugin::Config config;
        config.words = {"hunter2"};
        badWord->setConfig(config);
        EditorView *view = open("secrets.txt", "password hunter2\npassword hunter2\nuser admin\nuser admin\n");
        QTest::keyClicks(view, "password ");
        QTest::qWait(300);
        QCOMPARE(view->inlineSuggestion(), QString());
        QTest::keyClicks(view, "x");
        QTest::keyClick(view, Qt::Key_Return);
        QTest::keyClicks(view, "user ");
        QTRY_COMPARE(view->inlineSuggestion(), QStringLiteral("admin")); // other suggestions stay
        badWord->setConfig({});
    }

    // Filters see every source and may answer later; a suggestion over several lines shows its
    // first line with a note, Tab inserts all of it.
    void filtersAndSeveralLines()
    {
        createWindow();
        auto *providers = m_window->findChild<InlineSuggestionProviders *>();
        QVERIFY(providers);
        auto *prediction = plugin<TextPredictionPlugin>("org.wplus.textprediction");
        prediction->setOptions({false, false, 2}); // only the provider below
        FixedProvider provider;
        provider.answer = "first\nsecond\nthird";
        providers->add(&provider, "test.provider");
        EditorView *view = open("plain.txt", "x");
        QTest::keyClicks(view, "y");
        QTRY_VERIFY(view->inlineSuggestion().startsWith("first"));
        QVERIFY(view->inlineSuggestion().contains("+2"));
        QTest::keyClick(view, Qt::Key_Tab);
        QCOMPARE(text(view), QByteArray("xyfirst\nsecond\nthird"));

        UpperFilter filter;
        providers->addFilter(&filter);
        provider.answer = "later";
        QTest::keyClicks(view, " ");
        QTRY_COMPARE(view->inlineSuggestion(), QStringLiteral("LATER"));
        QCOMPARE(filter.sources.last(), QStringLiteral("test.provider"));
        // An outdated answer is not shown: typing on before the filter answered.
        QTest::keyClicks(view, "a");
        QTest::keyClicks(view, "b");
        QTRY_COMPARE(view->inlineSuggestion(), QStringLiteral("LATER"));
        QVERIFY(text(view).endsWith(" ab"));

        // The format's own suggestions go through the filters too.
        providers->remove(&provider);
        EditorView *json = open("items.json", "[\n  {\"id\": 1},\n  {\"id\": 2},\n  ");
        QTest::keyClicks(json, "{\"id\": ");
        QTRY_COMPARE(json->inlineSuggestion(), QStringLiteral("3"));
        QVERIFY(filter.sources.contains("format"));
        providers->removeFilter(&filter);
        prediction->setOptions({});
    }
};

QTEST_MAIN(TestGhostPlugins)
#include "tst_ghostplugins.moc"
