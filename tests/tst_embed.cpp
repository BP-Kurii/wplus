#include "TestUtil.h"

#include <wplus/wplus_embed.h>

#include <QtTest>

#include <string>

class TestEmbed : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    WPlusEditor *m_editor = nullptr;

    static std::string text(WPlusEditor *editor)
    {
        const int64_t length = wplus_editor_get_text(editor, nullptr, 0);
        std::string buffer(size_t(length) + 1, '\0');
        wplus_editor_get_text(editor, buffer.data(), length + 1);
        buffer.resize(size_t(length));
        return buffer;
    }

private slots:
    void init()
    {
        QCOMPARE(wplus_initialize(), 0); // QTEST_MAIN already created the application: accepted
        m_editor = wplus_editor_create(nullptr);
        QVERIFY(m_editor);
    }
    void cleanup()
    {
        wplus_editor_destroy(m_editor);
        m_editor = nullptr;
    }

    void versionAndEmptyEditor()
    {
        QCOMPARE(QByteArray(wplus_version()), QByteArray(WPLUS_TEST_VERSION));
        QCOMPARE(text(m_editor), std::string());
        QCOMPARE(QByteArray(wplus_editor_encoding(m_editor)), QByteArray("UTF-8"));
    }

    void setTextGetTextUndo()
    {
        QCOMPARE(wplus_editor_set_text(m_editor, "Gr\xC3\xBC\xC3\x9F" "e\nWelt"), 0);
        QCOMPARE(text(m_editor), std::string("Gr\xC3\xBC\xC3\x9F" "e\nWelt"));
        QCOMPARE(wplus_editor_is_modified(m_editor), 1);
        QCOMPARE(wplus_editor_undo(m_editor), 0);
        QCOMPARE(text(m_editor), std::string());
        QCOMPARE(wplus_editor_redo(m_editor), 0);
        QCOMPARE(text(m_editor), std::string("Gr\xC3\xBC\xC3\x9F" "e\nWelt"));
    }

    void smallBufferIsTruncatedButReportsTheFullLength()
    {
        wplus_editor_set_text(m_editor, "abcdef");
        char buffer[4] = {'x', 'x', 'x', 'x'};
        QCOMPARE(wplus_editor_get_text(m_editor, buffer, sizeof buffer), 6);
        QCOMPARE(QByteArray(buffer), QByteArray("abc"));
    }

    void loadAndSaveKeepTheFileEncoding()
    {
        const QString path = wplus::test::writeFile(m_dir, "latin.txt", "Gr\xFC\xDF" "e");
        QCOMPARE(wplus_editor_load(m_editor, path.toUtf8().constData()), 0);
        QCOMPARE(QByteArray(wplus_editor_encoding(m_editor)), QByteArray("Windows-1252"));
        QCOMPARE(text(m_editor), std::string("Gr\xC3\xBC\xC3\x9F" "e")); // returned as UTF-8

        QCOMPARE(wplus_editor_set_text(m_editor, "\xC3\x84rger"), 0); // "Ärger"
        const QString copy = m_dir.filePath("copy.txt");
        QCOMPARE(wplus_editor_save_as(m_editor, copy.toUtf8().constData()), 0);
        QCOMPARE(wplus::test::readFile(copy), QByteArray("\xC4rger")); // saved in Windows-1252
        QCOMPARE(wplus_editor_is_modified(m_editor), 0);
    }

    void errorsAreReported()
    {
        QCOMPARE(wplus_editor_load(m_editor, m_dir.filePath("missing.txt").toUtf8().constData()), -1);
        QVERIFY(std::strlen(wplus_last_error()) > 0);
        QCOMPARE(wplus_editor_save(m_editor), -1); // no file name yet
        QCOMPARE(wplus_editor_set_option(m_editor, "noSuchOption", 1), -1);
        QVERIFY(QByteArray(wplus_last_error()).contains("noSuchOption"));
        QCOMPARE(wplus_editor_load(m_editor, nullptr), -1);
    }

    void options()
    {
        QCOMPARE(wplus_editor_set_option(m_editor, WPLUS_OPTION_MINIMAP, 0), 0);
        QCOMPARE(wplus_editor_get_option(m_editor, WPLUS_OPTION_MINIMAP), 0);
        QCOMPARE(wplus_editor_set_option(m_editor, WPLUS_OPTION_WORD_WRAP, 2), 0);
        QCOMPARE(wplus_editor_get_option(m_editor, WPLUS_OPTION_WORD_WRAP), 2);
        QCOMPARE(wplus_editor_set_option(m_editor, WPLUS_OPTION_WORD_WRAP, 7), -1);
        QCOMPARE(wplus_editor_set_option(m_editor, WPLUS_OPTION_ZOOM, 150), 0);
        QCOMPARE(wplus_editor_get_option(m_editor, WPLUS_OPTION_ZOOM), 150);
        QCOMPARE(wplus_editor_set_option(m_editor, WPLUS_OPTION_LINE_NUMBERS, 0), 0);
        QCOMPARE(wplus_editor_get_option(m_editor, WPLUS_OPTION_LINE_NUMBERS), 0);
    }

    void callbackReportsChanges()
    {
        struct Counter
        {
            int contents = 0;
            int modified = 0;
        } counter;
        wplus_editor_set_callback(
            m_editor,
            [](WPlusEditor *, int event, void *user) {
                auto *c = static_cast<Counter *>(user);
                if (event == WPLUS_EVENT_CONTENTS_CHANGED)
                    ++c->contents;
                else if (event == WPLUS_EVENT_MODIFIED_CHANGED)
                    ++c->modified;
            },
            &counter);
        wplus_editor_set_text(m_editor, "x");
        QVERIFY(counter.contents >= 1);
        QCOMPARE(counter.modified, 1);
        wplus_editor_set_callback(m_editor, nullptr, nullptr);
        wplus_editor_set_text(m_editor, "y");
        QCOMPARE(counter.modified, 1);
    }

    void geometryAndVisibility()
    {
        wplus_editor_set_geometry(m_editor, 0, 0, 400, 300);
        wplus_editor_set_visible(m_editor, 0);
        wplus_editor_set_visible(m_editor, 1);
        wplus_editor_focus(m_editor);
        wplus_editor_destroy(nullptr); // harmless
    }
};

QTEST_MAIN(TestEmbed)
#include "tst_embed.moc"
