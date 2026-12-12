// The Hunspell reader with the real dictionaries in assets-test/dictionaries
// (downloaded, see its README; skipped while they are missing).

#include "TestUtil.h"
#include "spelling/SpellDictionary.h"

#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

QString dictionaryDir(const QString &language)
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR "/dictionaries/") + language;
}

} // namespace

class TestSpelling : public QObject
{
    Q_OBJECT

private:
    std::map<QString, std::unique_ptr<SpellDictionary>> m_loaded;

    SpellDictionary *dictionary(const QString &language)
    {
        auto &slot = m_loaded[language];
        if (!slot) {
            const QString dir = dictionaryDir(language);
            if (!QFile::exists(dir + QStringLiteral("/index.dic")))
                return nullptr;
            QElapsedTimer timer;
            timer.start();
            QString error;
            slot = SpellDictionary::load(dir + QStringLiteral("/index.aff"), dir + QStringLiteral("/index.dic"), &error);
            qInfo().noquote() << language << "loaded in" << timer.elapsed() << "ms," << (slot ? slot->wordCount() : 0)
                              << "entries" << error;
        }
        return slot.get();
    }

private slots:
    // A dictionary that makes compounds of one-letter words and a long word of them: the
    // compound check went one level deeper per letter until the stack overflowed.
    void longChainsOfShortWords()
    {
        QTemporaryDir dir;
        QFile aff(dir.filePath("t.aff"));
        QVERIFY(aff.open(QIODevice::WriteOnly));
        aff.write("SET UTF-8\nCOMPOUNDFLAG X\nCOMPOUNDMIN 1\n");
        aff.close();
        QFile dic(dir.filePath("t.dic"));
        QVERIFY(dic.open(QIODevice::WriteOnly));
        dic.write("2\na/X\nb/X\n");
        dic.close();
        const auto dictionary = SpellDictionary::load(dir.filePath("t.aff"), dir.filePath("t.dic"));
        QVERIFY(dictionary);
        QVERIFY(dictionary->check(u"ab"));
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!dictionary->check(QString(200000, QLatin1Char('a'))));
        QVERIFY(!dictionary->check(QString(60, QLatin1Char('a')) + QLatin1Char('c')));
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
    }

    void words_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QStringList>("right");
        QTest::addColumn<QStringList>("wrong");
        QTest::newRow("de") << "de"
                            << QStringList{"Haus", "Häuser", "gehen", "ging", "Straße", "STRASSE", "schönen", "Das",
                                           "Haustür", "Fehlertext", "Arbeitszimmer", "Fahrradschloss"}
                            << QStringList{"Fehlerrtext", "Hauss", "gehenn", "Strase"};
        QTest::newRow("en") << "en"
                            << QStringList{"house", "houses", "running", "receive", "The", "color", "HOUSE", "Berlin"}
                            << QStringList{"recieve", "teh", "housse", "berlinn"};
        QTest::newRow("en-GB") << "en-GB" << QStringList{"colour", "organise", "centre"} << QStringList{"colur"};
        QTest::newRow("fr") << "fr" << QStringList{"maison", "maisons", "été", "l'école", "parlerons"}
                            << QStringList{"maisonn", "ecole"};
        QTest::newRow("pl") << "pl" << QStringList{"dom", "domu", "pięknie", "książka", "książki"}
                            << QStringList{"ksiązka", "pienkny"};
        QTest::newRow("ru") << "ru" << QStringList{"дом", "домами", "красивый", "Москва"} << QStringList{"красивыйй", "дoм"};
        QTest::newRow("hu") << "hu" << QStringList{"ház", "házak", "házban", "szép", "magyar"} << QStringList{"hásban", "szépp"};
        QTest::newRow("it") << "it" << QStringList{"casa", "case", "bellissimo", "parlare"} << QStringList{"casaa", "parlaree"};
        QTest::newRow("cs") << "cs" << QStringList{"dům", "domy", "krásný", "mluvit"} << QStringList{"krásnýý", "mluvitt"};
        QTest::newRow("es") << "es" << QStringList{"casa", "casas", "corriendo", "año"} << QStringList{"corriendoo", "ano1"};
        QTest::newRow("pt") << "pt" << QStringList{"casa", "casas", "coração", "falamos"} << QStringList{"coraçao", "falamoss"};
        QTest::newRow("pt-PT") << "pt-PT" << QStringList{"casa", "coração", "facto"} << QStringList{"coraçãoo"};
    }
    void words()
    {
        QFETCH(QString, language);
        QFETCH(QStringList, right);
        QFETCH(QStringList, wrong);
        SpellDictionary *dict = dictionary(language);
        if (!dict)
            QSKIP("dictionary not downloaded (assets-test/dictionaries/README.md)");
        QStringList problems;
        for (const QString &word : right) {
            if (!dict->check(word))
                problems << QStringLiteral("rejected: ") + word;
        }
        for (const QString &word : wrong) {
            if (dict->check(word))
                problems << QStringLiteral("accepted: ") + word;
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral(", "))));
    }

    void suggestions_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("word");
        QTest::addColumn<QString>("expected");
        QTest::newRow("de compound") << "de" << "Fehlerrtext" << "Fehlertext";
        QTest::newRow("de sharp s") << "de" << "Strase" << "Straße";
        QTest::newRow("en swap") << "en" << "teh" << "the";
        QTest::newRow("en rep") << "en" << "recieve" << "receive";
        QTest::newRow("fr accent") << "fr" << "ecole" << "école";
        QTest::newRow("pl") << "pl" << "ksiązka" << "książka";
        QTest::newRow("pt tilde") << "pt" << "coraçao" << "coração";
        QTest::newRow("hu") << "hu" << "hásban" << "házban";
    }
    void suggestions()
    {
        QFETCH(QString, language);
        QFETCH(QString, word);
        QFETCH(QString, expected);
        SpellDictionary *dict = dictionary(language);
        if (!dict)
            QSKIP("dictionary not downloaded");
        QElapsedTimer timer;
        timer.start();
        const QStringList suggestions = dict->suggest(word, 8, 0); // no time limit: all candidates
        qInfo().noquote() << word << "->" << suggestions.join(QStringLiteral(", ")) << timer.elapsed() << "ms";
        QVERIFY2(suggestions.contains(expected), qPrintable(suggestions.join(QStringLiteral(", "))));
        // With the time limit the menu opens quickly, whatever the build.
        timer.restart();
        dict->suggest(word, 8, 300);
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
    }

    // The closest correction comes first (fewest edits), not the first one found.
    void bestSuggestionFirst_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("word");
        QTest::addColumn<QString>("first");
        QTest::newRow("de compound") << "de" << "Fehlerrtext" << "Fehlertext";
        QTest::newRow("de missing letter") << "de" << "Hauss" << "Haus";
        QTest::newRow("en swap") << "en" << "teh" << "the";
        QTest::newRow("en rep") << "en" << "recieve" << "receive";
        QTest::newRow("en case") << "en" << "berlin" << "Berlin";
    }
    void bestSuggestionFirst()
    {
        QFETCH(QString, language);
        QFETCH(QString, word);
        QFETCH(QString, first);
        SpellDictionary *dict = dictionary(language);
        if (!dict)
            QSKIP("dictionary not downloaded");
        const QStringList suggestions = dict->suggest(word, 8, 0);
        QVERIFY2(!suggestions.isEmpty() && suggestions.front() == first, qPrintable(suggestions.join(QStringLiteral(", "))));
        QVERIFY(suggestions.size() <= 8);
    }

    void userWords()
    {
        SpellDictionary *dict = dictionary(QStringLiteral("de"));
        if (!dict)
            QSKIP("dictionary not downloaded");
        QVERIFY(!dict->check(u"Wplusmeister"));
        dict->addWord(QStringLiteral("Wplusmeister"));
        QVERIFY(dict->check(u"Wplusmeister"));
        QVERIFY(dict->check(u"WPLUSMEISTER"));
    }
};

QTEST_MAIN(TestSpelling)
#include "tst_spelling.moc"
