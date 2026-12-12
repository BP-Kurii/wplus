// One w+ per user: a second start hands its files to the running one.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "cli/SingleInstance.h"
#include "editor/EditorView.h"

#include <QDir>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <atomic>
#include <thread>

using namespace wplus;

namespace {

QString uniqueName()
{
    return QStringLiteral("wplus-test-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
}

} // namespace

class TestSingleInstance : public QObject
{
    Q_OBJECT

private slots:
    void nameIsShortAndStable()
    {
        const QString name = SingleInstance::defaultName();
        QCOMPARE(name, SingleInstance::defaultName());
        QVERIFY(QFileInfo(name).fileName().startsWith("wplus-"));
#ifdef Q_OS_WIN
        QVERIFY(name.size() <= 24);
#else
        // In the user's own runtime folder, not in /tmp where another user could take the name first.
        QVERIFY(name.size() < 100); // Unix socket paths are limited (108 bytes)
        const QFileInfo folder(QFileInfo(name).absolutePath());
        QVERIFY2(!name.startsWith(QDir::tempPath() + "/wplus-"), qPrintable(name));
        QCOMPARE(folder.ownerId(), QFileInfo(QDir::homePath()).ownerId());
        QCOMPARE(folder.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther),
                 QFile::Permissions());
#endif
    }

    void nobodyListening()
    {
        QElapsedTimer clock;
        clock.start();
        const QString name = uniqueName();
        QVERIFY(!SingleInstance::sendToRunning({"a.txt"}, QDir::currentPath(), name));
        const qint64 check = clock.elapsed();
        SingleInstance first(name);
        QVERIFY(first.listen());
        qInfo("start-up cost: %lld ms to find no running w+, %lld ms to listen", static_cast<long long>(check),
              static_cast<long long>(clock.elapsed() - check));
        QVERIFY2(clock.elapsed() < 1000, "a start without a running w+ must not wait");
    }

    void filesReachTheRunningOne()
    {
        const QString name = uniqueName();
        SingleInstance running(name);
        QVERIFY(running.listen());
        QVERIFY(running.isListening());
        // A second listener on the same name is refused: that start would hand over its files.
        SingleInstance other(name);
        QVERIFY(!other.listen());

        QSignalSpy received(&running, &SingleInstance::filesReceived);
        QTemporaryDir dir;
        std::atomic<int> result{-1};
        // The second start blocks while it waits for the answer: in its own thread here.
        std::thread second([&] {
            result = SingleInstance::sendToRunning({"a.txt", "sub/b.txt", dir.filePath("abs.txt")}, dir.path(), name) ? 1 : 0;
        });
        QTRY_COMPARE(received.count(), 1);
        second.join();
        QCOMPARE(result.load(), 1);
        const QStringList files = received.first().first().toStringList();
        QCOMPARE(files, (QStringList{QDir(dir.path()).absoluteFilePath("a.txt"), QDir(dir.path()).absoluteFilePath("sub/b.txt"),
                                     dir.filePath("abs.txt")}));
        // Without files: just to the front.
        std::thread third([&] { result = SingleInstance::sendToRunning({}, dir.path(), name) ? 1 : 0; });
        QTRY_COMPARE(received.count(), 2);
        third.join();
        QCOMPARE(result.load(), 1);
        QVERIFY(received.last().first().toStringList().isEmpty());
    }

    // Explorer starts one process per selected file, all at once: one becomes the w+, the others
    // hand their files to it, even while its window is still being made.
    void startsAtTheSameMomentShareOneWindow()
    {
        const QString name = uniqueName();
        SingleInstance primary(name);
        QCOMPARE(primary.claim({"first.txt"}, QDir::currentPath(), 3000), SingleInstance::Role::Primary);
        QVERIFY(primary.isListening());
        QSignalSpy received(&primary, &SingleInstance::filesReceived);
        // Four more starts while the primary's window is not there yet (not receiving).
        std::atomic<int> handedOver{0};
        std::vector<std::thread> others;
        for (int i = 0; i < 4; ++i) {
            others.emplace_back([&, i] {
                SingleInstance other(name);
                if (other.claim({QStringLiteral("file%1.txt").arg(i)}, QDir::currentPath(), 5000) == SingleInstance::Role::HandedOver)
                    ++handedOver;
            });
        }
        QTRY_COMPARE(handedOver.load(), 4);
        for (std::thread &thread : others)
            thread.join();
        QCOMPARE(received.count(), 0); // kept until the window is ready
        primary.setReceiving(true);
        QCOMPARE(received.count(), 4);
        // The lock lives in this user's folder.
        QVERIFY(QFileInfo::exists(SingleInstance::lockPath(name)));
    }

    void theWindowOpensThem()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        QVERIFY(settings.values().singleInstance); // on by default
        MainWindow window(&settings);
        const QString path = test::writeFile(dir, "handed.txt", "from the second start\n");
        window.openFromOtherStart({path});
        QVERIFY(window.currentEditor());
        QCOMPARE(window.currentEditor()->document()->filePath(), QFileInfo(path).absoluteFilePath());
    }
};

QTEST_MAIN(TestSingleInstance)
#include "tst_singleinstance.moc"
