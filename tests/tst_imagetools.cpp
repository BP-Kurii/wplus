// Pictures for the graphic view: recognized by their content, compared pixel by pixel.
#include "core/ImageTools.h"

#include <QTest>

using namespace wplus;

namespace {

Pixels solid(int width, int height, quint32 bgra)
{
    Pixels pixels{width, height, QByteArray(qsizetype(width) * height * 4, '\0')};
    for (qsizetype i = 0; i < pixels.data.size(); i += 4) {
        pixels.data[i] = char(bgra & 0xff);
        pixels.data[i + 1] = char(bgra >> 8 & 0xff);
        pixels.data[i + 2] = char(bgra >> 16 & 0xff);
        pixels.data[i + 3] = char(bgra >> 24 & 0xff);
    }
    return pixels;
}

QByteArray bmpHeader()
{
    QByteArray head("BM", 2);
    head += QByteArray(8, '\0');
    head += QByteArray("\x36\0\0\0", 4);  // pixel data at 54
    head += QByteArray("\x28\0\0\0", 4);  // BITMAPINFOHEADER
    head += QByteArray("\x02\0\0\0\x02\0\0\0", 8);
    head += QByteArray("\x01\0\x18\0", 4); // 1 plane, 24 bits
    head += QByteArray(24, '\0');
    return head;
}

} // namespace

class ImageToolsTest : public QObject
{
    Q_OBJECT

private slots:
    void picturesByTheirContent_data()
    {
        QTest::addColumn<QByteArray>("head");
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("kind");
        const int image = int(MediaKind::Image), video = int(MediaKind::Video), none = int(MediaKind::None);
        QTest::newRow("png named .dat") << QByteArray("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16) << "x.dat" << image;
        QTest::newRow("jpeg") << QByteArray("\xff\xd8\xff\xe0\0\x10JFIF", 10) << "x" << image;
        QTest::newRow("gif") << QByteArray("GIF89a\x01\0") << "a.txt" << image;
        QTest::newRow("webp") << QByteArray("RIFF\x10\0\0\0WEBPVP8 ", 16) << "" << image;
        QTest::newRow("avi is a video") << QByteArray("RIFF\x10\0\0\0AVI LIST", 16) << "" << video;
        QTest::newRow("bmp") << bmpHeader() << "" << image;
        QTest::newRow("BM in text") << QByteArray("BMW is a car brand and this is plain text.") << "cars.txt" << none;
        QTest::newRow("tiff") << QByteArray("II*\0\x08\0\0\0", 8) << "" << image;
        QTest::newRow("psd") << QByteArray("8BPS\0\x01") << "" << image;
        QTest::newRow("qoi") << QByteArray("qoif\0\0\0\x02") << "" << image;
        QTest::newRow("ico") << QByteArray("\0\0\x01\0\x01\0\x10\x10\0\0\x01\0\x20\0\x68\x04\0\0\x16\0\0\0", 22) << "" << image;
        QTest::newRow("pnm") << QByteArray("P6\n2 2\n255\n") << "" << image;
        QTest::newRow("heic") << QByteArray("\0\0\0\x18" "ftypheic\0\0\0\0", 16) << "" << image;
        QTest::newRow("mp4") << QByteArray("\0\0\0\x18" "ftypisom\0\0\0\0", 16) << "" << video;
        QTest::newRow("mkv") << QByteArray("\x1a\x45\xdf\xa3\x01\0", 6) << "" << video;
        QTest::newRow("mpeg program stream") << QByteArray("\0\0\x01\xba\x44\0", 6) << "x" << video;
        QTest::newRow("mpeg video") << QByteArray("\0\0\x01\xb3\x14\0", 6) << "" << video;
        QTest::newRow("wmv") << QByteArray("\x30\x26\xb2\x75\x8e\x66\xcf\x11\xa6\xd9", 10) << "" << video;
        QByteArray ts(188 * 5, '\xff');
        for (int at = 0; at < ts.size(); at += 188)
            ts[at] = 0x47;
        QTest::newRow("mpeg transport stream") << ts << "" << video;
        QByteArray m2ts(192 * 5, '\xff');
        for (int at = 4; at < m2ts.size(); at += 192)
            m2ts[at] = 0x47;
        QTest::newRow("m2ts") << m2ts << "" << video;
        QTest::newRow("one G is no stream") << QByteArray("Gallery of notes\n") << "" << none;
        QTest::newRow("svg") << QByteArray("<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\"/>") << "" << image;
        QTest::newRow("svg by name") << QByteArray("<!-- drawing -->") << "a.svg" << image;
        QTest::newRow("html with svg") << QByteArray("<html><body><svg></svg></body></html>") << "a.html" << none;
        QTest::newRow("tga by name") << QByteArray("\0\0\x02\0\0\0\0\0", 8) << "a.TGA" << image;
        QTest::newRow("json") << QByteArray("{\"a\": 1}") << "a.json" << none;
        QTest::newRow("text named .mp4") << QByteArray("just some notes\nnot a video\n") << "notes.mp4" << none;
        QTest::newRow("empty") << QByteArray() << "x.png" << none;
    }
    void picturesByTheirContent()
    {
        QFETCH(QByteArray, head);
        QFETCH(QString, name);
        QFETCH(int, kind);
        QCOMPARE(int(detectMedia(head, name)), kind);
    }

    void equalPicturesHaveNoDifference()
    {
        const PixelDifference difference = comparePixels(solid(3, 2, 0xff336699), solid(3, 2, 0xff336699));
        QCOMPARE(difference.different, 0);
        QCOMPARE(difference.total, 6);
        QCOMPARE(difference.largest, 0);
        QCOMPARE(difference.gray.width, 3);
        // gray: black and opaque; marks: all transparent
        QCOMPARE(difference.gray.data.mid(0, 4), QByteArray("\0\0\0\xff", 4));
        QCOMPARE(difference.marks.data, QByteArray(6 * 4, '\0'));
    }

    void grayIsTheLargestChannelDifference()
    {
        Pixels a = solid(2, 1, 0xff102030);
        Pixels b = a;
        // second pixel: B +5, G -40, R +1
        b.data[4] = char(0x30 + 5);
        b.data[5] = char(0x20 - 0x18);
        b.data[6] = char(0x10 + 1);
        const PixelDifference difference = comparePixels(a, b);
        QCOMPARE(difference.different, 1);
        QCOMPARE(difference.largest, 0x18);
        QCOMPARE(uchar(difference.gray.data[4]), uchar(0x18));
        QCOMPARE(uchar(difference.gray.data[0]), uchar(0));
        // the differing pixel red and opaque, the equal one transparent
        QCOMPARE(difference.marks.data.mid(4, 4), QByteArray("\0\0\xff\xff", 4));
        QCOMPARE(difference.marks.data.mid(0, 4), QByteArray(4, '\0'));
        // alpha counts too
        b = a;
        b.data[3] = char(0x80);
        QCOMPARE(comparePixels(a, b).largest, 0x7f);
    }

    void differentSizesAreAlignedTopLeft()
    {
        const PixelDifference difference = comparePixels(solid(2, 2, 0xff000000), solid(3, 1, 0xff000000));
        QCOMPARE(difference.gray.width, 3);
        QCOMPARE(difference.gray.height, 2);
        QCOMPARE(difference.total, 6);
        // equal: (0,0), (1,0); only in one picture: (2,0), (0,1), (1,1), (2,1)
        QCOMPARE(difference.different, 4);
        QCOMPARE(difference.largest, 255);
        QVERIFY(comparePixels(Pixels(), Pixels()).gray.isNull());
    }
};

QTEST_GUILESS_MAIN(ImageToolsTest)
#include "tst_imagetools.moc"
