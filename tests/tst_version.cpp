// Version and build number: one source (CMakeLists.txt and build-number.txt) for
// the program, its file properties and "About w+".

#include "TestUtil.h"
#include "wplus_version.h"

#include <QFile>
#include <QRegularExpression>
#include <QtTest>

class TestVersion : public QObject
{
    Q_OBJECT

private slots:
    void versionAndBuildNumber()
    {
        QVERIFY(QRegularExpression(QStringLiteral("^\\d+\\.\\d+\\.\\d+$")).match(QStringLiteral(WPLUS_VERSION)).hasMatch());
        QCOMPARE(QStringLiteral(WPLUS_VERSION),
                 QStringLiteral("%1.%2.%3").arg(WPLUS_VERSION_MAJOR).arg(WPLUS_VERSION_MINOR).arg(WPLUS_VERSION_PATCH));
        QVERIFY(WPLUS_BUILD_NUMBER >= 0);
        QCOMPARE(QStringLiteral(WPLUS_VERSION_FULL),
                 QStringLiteral("%1 (Build %2)").arg(QStringLiteral(WPLUS_VERSION)).arg(WPLUS_BUILD_NUMBER));
    }

    // The build number compiled in is the one in build-number.txt (CMake reconfigures when it changes).
    void buildNumberFromTheFile()
    {
        QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/build-number.txt"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readLine().trimmed().toInt(), WPLUS_BUILD_NUMBER);
    }
};

QTEST_GUILESS_MAIN(TestVersion)
#include "tst_version.moc"
