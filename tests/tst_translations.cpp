#include "TestUtil.h"
#include "app/Translations.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTranslator>
#include <QXmlStreamReader>
#include <QtTest>

using namespace wplus;

class TestTranslations : public QObject
{
    Q_OBJECT

private slots:
    void germanTranslationIsEmbedded()
    {
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/i18n/wplus_de.qm")));
        QCOMPARE(translator.translate("wplus::MainWindow", "&File"), QStringLiteral("&Datei"));
        QCOMPARE(translator.translate("wplus::PreferencesDialog", "General"), QStringLiteral("Allgemein"));
    }

    // Every UI text must be translated. When this fails after changing texts,
    // run the update_translations target and translate the new entries.
    void everyTextIsTranslated_data()
    {
        QTest::addColumn<QString>("file");
        const QDir dir(QStringLiteral(WPLUS_SOURCE_DIR "/translations"));
        for (const QString &file : dir.entryList({QStringLiteral("wplus_*.ts")}))
            QTest::newRow(qPrintable(file)) << dir.filePath(file);
    }

    void everyTextIsTranslated()
    {
        QFETCH(QString, file);
        QFile ts(file);
        QVERIFY(ts.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(&ts);
        QString source;
        QStringList missing;
        while (xml.readNextStartElement() || !xml.atEnd()) {
            if (!xml.isStartElement())
                continue;
            if (xml.name() == QLatin1String("source")) {
                source = xml.readElementText();
            } else if (xml.name() == QLatin1String("translation")) {
                const QString type = xml.attributes().value(QLatin1String("type")).toString();
                const QString text = xml.readElementText(QXmlStreamReader::IncludeChildElements);
                if (type == QLatin1String("unfinished") || (text.isEmpty() && type != QLatin1String("vanished")
                                                            && type != QLatin1String("obsolete")))
                    missing << source;
            }
        }
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QVERIFY2(missing.isEmpty(), qPrintable(QStringLiteral("untranslated: ") + missing.join(QStringLiteral(" | "))));
    }

    void installTranslatesOwnAndQtTexts()
    {
        QCOMPARE(installTranslations(QStringLiteral("de")), QStringLiteral("de"));
        QCOMPARE(QCoreApplication::translate("wplus::MainWindow", "&View"), QStringLiteral("&Ansicht"));
        // Qt's standard buttons (e.g. in the "Save changes?" question) come from Qt's catalog.
        QCOMPARE(QCoreApplication::translate("QPlatformTheme", "Cancel"), QStringLiteral("Abbrechen"));
    }

    // Every language of the list comes with an embedded translation.
    void shippedLanguagesAreEmbedded()
    {
        for (const auto &[code, name] : availableLanguages()) {
            if (code == QLatin1String("en"))
                continue;
            QTranslator translator;
            QVERIFY2(translator.load(QStringLiteral(":/i18n/wplus_%1.qm").arg(code)), qPrintable(code));
            // "&File" is "&File" in Italian too; "&View" differs in every shipped language.
            const QString view = translator.translate("wplus::MainWindow", "&View");
            QVERIFY2(!view.isEmpty() && view != QLatin1String("&View"), qPrintable(code));
        }
    }

    void pluralFormsFollowTheLanguage()
    {
        QCOMPARE(pluralForm(QStringLiteral("de"), 1), 0);
        QCOMPARE(pluralForm(QStringLiteral("de"), 0), 1);
        QCOMPARE(pluralForm(QStringLiteral("fr"), 0), 0);
        QCOMPARE(pluralForm(QStringLiteral("fr"), 2), 1);
        QCOMPARE(pluralForm(QStringLiteral("ja"), 5), 0);
        QCOMPARE(pluralForm(QStringLiteral("zh_CN"), 1), 0);
        QCOMPARE(pluralForm(QStringLiteral("zh_TW"), 7), 0);
        QCOMPARE(pluralForm(QStringLiteral("nl"), 1), 0);
        QCOMPARE(pluralForm(QStringLiteral("da"), 2), 1);
        QCOMPARE(pluralForm(QStringLiteral("ru"), 21), 0);
        QCOMPARE(pluralForm(QStringLiteral("ru"), 23), 1);
        QCOMPARE(pluralForm(QStringLiteral("ru"), 12), 2);
        QCOMPARE(pluralForm(QStringLiteral("pl"), 1), 0);
        QCOMPARE(pluralForm(QStringLiteral("pl"), 22), 1);
        QCOMPARE(pluralForm(QStringLiteral("pl"), 21), 2);
    }

    // The system's UI language picks a shipped one: Chinese by script or region.
    void systemLanguagesAreMatched()
    {
        const QStringList shipped = {"en", "de", "da", "nl", "zh_CN", "zh_TW"};
        QCOMPARE(matchUiLanguage("de-AT", shipped), QStringLiteral("de"));
        QCOMPARE(matchUiLanguage("nl-BE", shipped), QStringLiteral("nl"));
        QCOMPARE(matchUiLanguage("da", shipped), QStringLiteral("da"));
        QCOMPARE(matchUiLanguage("zh-CN", shipped), QStringLiteral("zh_CN"));
        QCOMPARE(matchUiLanguage("zh-Hans-SG", shipped), QStringLiteral("zh_CN"));
        QCOMPARE(matchUiLanguage("zh-TW", shipped), QStringLiteral("zh_TW"));
        QCOMPARE(matchUiLanguage("zh-HK", shipped), QStringLiteral("zh_TW"));
        QCOMPARE(matchUiLanguage("zh-Hant-TW", shipped), QStringLiteral("zh_TW"));
        QCOMPARE(matchUiLanguage("zh", shipped), QStringLiteral("zh_CN"));
        QCOMPARE(matchUiLanguage("fr-FR", shipped), QString());
        QCOMPARE(matchUiLanguage("pt-BR", {"pt_BR", "pt"}), QStringLiteral("pt_BR"));
    }

    // The user's own translation: a .ts file read as it is, listed as a language.
    void ownTranslationsAreRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile ts(dir.filePath(QStringLiteral("wplus_nl.ts")));
        QVERIFY(ts.open(QIODevice::WriteOnly));
        ts.write(R"(<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="nl" sourcelanguage="en">
<context>
    <name>wplus::MainWindow</name>
    <message>
        <source>&amp;File</source>
        <translation>&amp;Bestand</translation>
    </message>
    <message>
        <source>&amp;View</source>
        <translation type="unfinished">B&amp;eeld</translation>
    </message>
    <message numerus="yes">
        <source>%n cursor(s)</source>
        <translation>
            <numerusform>%n cursor</numerusform>
            <numerusform>%n cursors</numerusform>
        </translation>
    </message>
</context>
</TS>
)");
        ts.close();
        setUserTranslationFolder(dir.path());
        const auto languages = availableLanguages();
        QVERIFY(std::any_of(languages.begin(), languages.end(), [](const auto &l) {
            return l.first == QLatin1String("nl") && l.second == QLatin1String("Nederlands");
        }));
        const auto translator = loadUserTranslation(QStringLiteral("wplus"), QStringLiteral("nl"));
        QVERIFY(translator);
        QCOMPARE(translator->translate("wplus::MainWindow", "&File"), QStringLiteral("&Bestand"));
        QVERIFY(translator->translate("wplus::MainWindow", "&View").isEmpty()); // unfinished: English
        QCOMPARE(translator->translate("wplus::MainWindow", "%n cursor(s)", nullptr, 1), QStringLiteral("%n cursor"));
        QCOMPARE(translator->translate("wplus::MainWindow", "%n cursor(s)", nullptr, 3), QStringLiteral("%n cursors"));
        QVERIFY(!loadUserTranslation(QStringLiteral("wplus"), QStringLiteral("sv")));
        QVERIFY(isLanguageCode(QStringLiteral("pt_BR")));
        QVERIFY(!isLanguageCode(QStringLiteral("../x")));
        setUserTranslationFolder(QString());
    }

    void systemLanguageFallsBackToEnglish()
    {
        QCOMPARE(resolveLanguage(QStringLiteral("de")), QStringLiteral("de"));
        const QString resolved = resolveLanguage(QString());
        QVERIFY(resolved == QLatin1String("de") || resolved == QLatin1String("en"));
    }
};

QTEST_MAIN(TestTranslations)
#include "tst_translations.moc"
