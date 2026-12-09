#include "BinaryFormats.h"
#include "RegionBuilder.h"

#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <deque>

namespace wplus::binary {

namespace {

QString exifTagName(int tag, bool gps)
{
    static const QHash<int, const char *> gpsTags{
        {0x0000, "GPSVersionID"},   {0x0001, "GPSLatitudeRef"}, {0x0002, "GPSLatitude"},     {0x0003, "GPSLongitudeRef"},
        {0x0004, "GPSLongitude"},   {0x0005, "GPSAltitudeRef"}, {0x0006, "GPSAltitude"},     {0x0007, "GPSTimeStamp"},
        {0x0010, "GPSImgDirectionRef"}, {0x0011, "GPSImgDirection"}, {0x001D, "GPSDateStamp"}};
    static const QHash<int, const char *> tags{
        {0x0100, "ImageWidth"},       {0x0101, "ImageLength"},       {0x0103, "Compression"},
        {0x010E, "ImageDescription"}, {0x010F, "Make"},              {0x0110, "Model"},
        {0x0112, "Orientation"},      {0x011A, "XResolution"},       {0x011B, "YResolution"},
        {0x0128, "ResolutionUnit"},   {0x0131, "Software"},          {0x0132, "DateTime"},
        {0x013B, "Artist"},           {0x0201, "JPEGInterchangeFormat"}, {0x0202, "JPEGInterchangeFormatLength"},
        {0x0213, "YCbCrPositioning"}, {0x8298, "Copyright"},         {0x829A, "ExposureTime"},
        {0x829D, "FNumber"},          {0x8769, "ExifIFDPointer"},    {0x8822, "ExposureProgram"},
        {0x8825, "GPSInfoIFDPointer"}, {0x8827, "ISOSpeedRatings"},  {0x9000, "ExifVersion"},
        {0x9003, "DateTimeOriginal"}, {0x9004, "DateTimeDigitized"}, {0x9010, "OffsetTime"},
        {0x9011, "OffsetTimeOriginal"}, {0x9101, "ComponentsConfiguration"}, {0x9201, "ShutterSpeedValue"},
        {0x9202, "ApertureValue"},    {0x9204, "ExposureBiasValue"}, {0x9205, "MaxApertureValue"},
        {0x9207, "MeteringMode"},     {0x9208, "LightSource"},       {0x9209, "Flash"},
        {0x920A, "FocalLength"},      {0x927C, "MakerNote"},         {0x9286, "UserComment"},
        {0x9290, "SubSecTime"},       {0x9291, "SubSecTimeOriginal"}, {0x9292, "SubSecTimeDigitized"},
        {0xA000, "FlashpixVersion"},  {0xA001, "ColorSpace"},        {0xA002, "PixelXDimension"},
        {0xA003, "PixelYDimension"},  {0xA005, "InteroperabilityIFDPointer"}, {0xA217, "SensingMethod"},
        {0xA401, "CustomRendered"},   {0xA402, "ExposureMode"},      {0xA403, "WhiteBalance"},
        {0xA404, "DigitalZoomRatio"}, {0xA405, "FocalLengthIn35mmFilm"}, {0xA406, "SceneCaptureType"},
        {0xA420, "ImageUniqueID"},    {0xA431, "BodySerialNumber"},  {0xA432, "LensSpecification"},
        {0xA433, "LensMake"},         {0xA434, "LensModel"},         {0x0001, "InteroperabilityIndex"},
        {0x0002, "InteroperabilityVersion"}};
    const auto &table = gps ? gpsTags : tags;
    if (const auto it = table.find(tag); it != table.end())
        return QString::fromLatin1(*it);
    return QStringLiteral("Tag 0x") + QString::number(tag, 16).toUpper().rightJustified(4, QLatin1Char('0'));
}

// Bytes per value of a TIFF field type (0: unknown).
int typeSize(int type)
{
    switch (type) {
    case 1: case 2: case 6: case 7: return 1; // BYTE ASCII SBYTE UNDEFINED
    case 3: case 8: return 2;                 // SHORT SSHORT
    case 4: case 9: case 11: return 4;        // LONG SLONG FLOAT
    case 5: case 10: case 12: return 8;       // RATIONAL SRATIONAL DOUBLE
    default: return 0;
    }
}

QString typeLabel(int type, quint32 count)
{
    static const char *names[] = {"?", "BYTE", "ASCII", "SHORT", "LONG", "RATIONAL", "SBYTE", "UNDEFINED",
                                  "SSHORT", "SLONG", "SRATIONAL", "FLOAT", "DOUBLE"};
    const QString name = QString::fromLatin1(type >= 1 && type <= 12 ? names[type] : names[0]);
    return count == 1 ? name : QStringLiteral("%1[%2]").arg(name).arg(count);
}

// The value of a TIFF field as text.
QString tiffValue(const RegionBuilder &b, int type, quint32 count, qint64 at, bool big)
{
    if (type == 2) { // ASCII up to the NUL
        QByteArray text = b.bytes(at, std::min<quint32>(count, 4096));
        const qsizetype nul = text.indexOf('\0');
        if (nul >= 0)
            text.truncate(nul);
        return QString::fromLatin1(text);
    }
    if (type == 7 || type == 1 || type == 6) { // bytes: text if it is printable
        const QByteArray data = b.bytes(at, std::min<quint32>(count, 64));
        const bool printable = std::all_of(data.begin(), data.end(), [](char c) { return c == 0 || (c >= 0x20 && c < 0x7F); });
        if (printable && !data.isEmpty())
            return QString::fromLatin1(QByteArray(data).replace('\0', ' ').trimmed());
        return QString::fromLatin1(data.left(16).toHex(' ').toUpper()) + (count > 16 ? QStringLiteral(" …") : QString());
    }
    QStringList values;
    const int size = typeSize(type);
    for (quint32 i = 0; i < std::min<quint32>(count, 8); ++i) {
        const qint64 p = at + qint64(i) * size;
        switch (type) {
        case 3: values << QString::number(b.number(p, 2, big)); break;
        case 8: values << QString::number(qint16(b.number(p, 2, big))); break;
        case 4: values << QString::number(b.number(p, 4, big)); break;
        case 9: values << QString::number(qint32(b.number(p, 4, big))); break;
        case 5: values << QStringLiteral("%1/%2").arg(b.number(p, 4, big)).arg(b.number(p + 4, 4, big)); break;
        case 10:
            values << QStringLiteral("%1/%2").arg(qint32(b.number(p, 4, big))).arg(qint32(b.number(p + 4, 4, big)));
            break;
        default: values << QStringLiteral("?"); break;
        }
    }
    return values.join(QStringLiteral(", ")) + (count > 8 ? QStringLiteral(", …") : QString());
}

// EXIF: a TIFF structure at `base` inside the APP1 segment `segment` (up to `limit`).
void parseTiff(RegionBuilder &b, qint64 base, qint64 limit, int segment)
{
    const QByteArray order = b.bytes(base, 2);
    const bool big = order == "MM";
    if (order != "II" && order != "MM")
        return;
    const int header = b.section(QStringLiteral("TIFF header"), BinaryCategory::Header, base, base + 8, segment);
    b.field(QStringLiteral("ByteOrder"), QStringLiteral("ASCII[2]"),
            big ? QStringLiteral("MM (big endian)") : QStringLiteral("II (little endian)"), base, 2, header);
    b.numberField(QStringLiteral("Magic"), base + 2, 2, big, header);
    const quint32 first = quint32(b.numberField(QStringLiteral("IFD0 offset"), base + 4, 4, big, header));

    struct Pending
    {
        quint32 offset;
        QString name;
        bool gps;
    };
    std::deque<Pending> queue{{first, QStringLiteral("IFD0"), false}};
    QSet<quint32> visited;
    qint64 thumbnail = -1;
    qint64 thumbnailLength = 0;
    while (!queue.empty() && !b.stop()) {
        const Pending ifd = queue.front();
        queue.pop_front();
        if (ifd.offset == 0 || visited.contains(ifd.offset) || base + ifd.offset + 2 > limit)
            continue;
        visited.insert(ifd.offset);
        const qint64 start = base + ifd.offset;
        const int count = int(b.number(start, 2, big));
        const qint64 end = std::min(limit, start + 2 + qint64(count) * 12 + 4);
        const int section = b.section(ifd.name, BinaryCategory::Index, start, end, segment);
        b.numberField(QStringLiteral("Entries"), start, 2, big, section);
        for (int i = 0; i < count && !b.stop(); ++i) {
            const qint64 entry = start + 2 + qint64(i) * 12;
            if (entry + 12 > limit)
                break;
            const int tag = int(b.number(entry, 2, big));
            const int type = int(b.number(entry + 2, 2, big));
            const quint32 values = quint32(b.number(entry + 4, 4, big));
            const qint64 size = qint64(typeSize(type)) * values;
            const QString name = exifTagName(tag, ifd.gps);
            const bool inline_ = size <= 4;
            const qint64 at = inline_ ? entry + 8 : base + qint64(b.number(entry + 8, 4, big));
            const QString value = typeSize(type) > 0 && (inline_ || at + size <= limit) ? tiffValue(b, type, values, at, big)
                                                                                         : QString();
            // The 12-byte entry; a value that does not fit in it lies elsewhere in the segment.
            // The data inspector's rows: the tag, its type and value.
            const std::vector<std::pair<QString, QString>> details{
                {QStringLiteral("Tag"), QStringLiteral("%1 (0x%2)").arg(name, QString::number(tag, 16).toUpper().rightJustified(4, QLatin1Char('0')))},
                {QStringLiteral("Type"), typeLabel(type, values)},
                {QStringLiteral("Value"), value},
                {QStringLiteral("IFD"), ifd.name}};
            b.setDetails(b.field(name, QStringLiteral("IFD entry, %1").arg(typeLabel(type, values)),
                                 inline_ ? value : QStringLiteral("→ offset 0x%1").arg(QString::number(at - base, 16).toUpper()),
                                 entry, 12, section),
                         details);
            if (!inline_ && size > 0 && at + size <= limit)
                b.setDetails(b.field(name, typeLabel(type, values), value, at, size, segment), details);
            const quint32 pointer = quint32(b.number(entry + 8, 4, big));
            if (tag == 0x8769 && !ifd.gps)
                queue.push_back({pointer, QStringLiteral("Exif IFD"), false});
            else if (tag == 0x8825 && !ifd.gps)
                queue.push_back({pointer, QStringLiteral("GPS IFD"), true});
            else if (tag == 0xA005 && !ifd.gps)
                queue.push_back({pointer, QStringLiteral("Interoperability IFD"), false});
            else if (tag == 0x0201)
                thumbnail = base + pointer;
            else if (tag == 0x0202)
                thumbnailLength = pointer;
        }
        b.numberField(QStringLiteral("Next IFD"), end - 4, 4, big, section);
        const quint32 next = quint32(b.number(end - 4, 4, big));
        if (ifd.name == QLatin1String("IFD0") && next != 0)
            queue.push_back({next, QStringLiteral("IFD1 (thumbnail)"), false});
    }
    if (thumbnail > 0 && thumbnailLength > 0 && thumbnail + thumbnailLength <= limit)
        b.section(QStringLiteral("Thumbnail (JPEG)"), BinaryCategory::Data, thumbnail, thumbnail + thumbnailLength, segment);
}

QString markerName(int marker)
{
    if (marker >= 0xE0 && marker <= 0xEF)
        return QStringLiteral("APP%1").arg(marker - 0xE0);
    if (marker >= 0xD0 && marker <= 0xD7)
        return QStringLiteral("RST%1").arg(marker - 0xD0);
    static const QHash<int, const char *> names{
        {0xC0, "SOF0 (baseline)"},    {0xC1, "SOF1 (extended)"},  {0xC2, "SOF2 (progressive)"}, {0xC3, "SOF3 (lossless)"},
        {0xC4, "DHT (Huffman tables)"}, {0xCC, "DAC"},            {0xDB, "DQT (quantization tables)"},
        {0xDA, "SOS (start of scan)"}, {0xDD, "DRI (restart interval)"}, {0xFE, "COM (comment)"},
        {0xD8, "SOI (start of image)"}, {0xD9, "EOI (end of image)"}};
    if (const auto it = names.find(marker); it != names.end())
        return QString::fromLatin1(*it);
    if (marker >= 0xC5 && marker <= 0xCF)
        return QStringLiteral("SOF%1").arg(marker - 0xC0);
    return QStringLiteral("Marker 0x%1").arg(marker, 2, 16, QLatin1Char('0')).toUpper();
}

// The end of the entropy-coded data that starts at `from`: the next marker (0xFF that is
// not followed by 0x00 or a restart marker).
qint64 scanEnd(const RegionBuilder &b, qint64 from)
{
    constexpr qint64 kBlock = 1 << 20;
    for (qint64 at = from; at < b.size(); at += kBlock - 1) {
        const QByteArray block = b.bytes(at, kBlock);
        for (qsizetype i = 0; i + 1 < block.size(); ++i) {
            if (quint8(block[i]) != 0xFF)
                continue;
            const quint8 next = quint8(block[i + 1]);
            if (next != 0x00 && !(next >= 0xD0 && next <= 0xD7) && next != 0xFF)
                return at + i;
        }
        if (block.size() < kBlock)
            break;
    }
    return b.size();
}

} // namespace

int JpegFormat::detect(const QString &fileName, QByteArrayView head) const
{
    Q_UNUSED(fileName);
    return head.size() >= 3 && quint8(head[0]) == 0xFF && quint8(head[1]) == 0xD8 && quint8(head[2]) == 0xFF ? 100 : 0;
}

BinaryStructure JpegFormat::analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                    const std::atomic_bool &cancelled) const
{
    RegionBuilder b(size, read, cancelled);
    qint64 pos = 0;
    while (pos + 2 <= size && !b.stop()) {
        if (b.number(pos, 1, true) != 0xFF) {
            b.section(QStringLiteral("Unknown data"), BinaryCategory::Other, pos, size);
            break;
        }
        const int marker = int(b.number(pos + 1, 1, true));
        if (marker == 0xFF) { // fill byte
            ++pos;
            continue;
        }
        const bool standalone = marker == 0xD8 || marker == 0xD9 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7);
        if (standalone) {
            const int s = b.section(markerName(marker), BinaryCategory::Signature, pos, pos + 2);
            b.numberField(QStringLiteral("Marker"), pos, 2, true, s);
            pos += 2;
            if (marker == 0xD9) {
                if (pos < size)
                    b.section(QStringLiteral("Data after the image"), BinaryCategory::Other, pos, size);
                break;
            }
            continue;
        }
        const qint64 length = qint64(b.number(pos + 2, 2, true));
        const qint64 end = std::min(size, pos + 2 + std::max<qint64>(2, length));
        const qint64 data = pos + 4;
        QString name = markerName(marker);
        BinaryCategory category = BinaryCategory::Header;
        if (marker >= 0xE0 && marker <= 0xEF) {
            category = BinaryCategory::Metadata;
            const QByteArray id = b.bytes(data, std::min<qint64>(32, end - data));
            const qsizetype nul = id.indexOf('\0');
            if (nul > 0)
                name += QLatin1Char(' ') + QString::fromLatin1(id.left(nul) == "http://ns.adobe.com/xap/1.0/" ? QByteArray("XMP") : id.left(nul));
        } else if (marker == 0xFE) {
            category = BinaryCategory::Text;
        }
        const int s = b.section(name, category, pos, end);
        b.numberField(QStringLiteral("Marker"), pos, 2, true, s);
        b.numberField(QStringLiteral("Length"), pos + 2, 2, true, s);

        if (marker == 0xE0 && b.bytes(data, 5) == QByteArray("JFIF\0", 5)) {
            b.textField(QStringLiteral("Identifier"), data, 5, s);
            b.field(QStringLiteral("Version"), QStringLiteral("UInt8[2]"),
                    QStringLiteral("%1.%2").arg(b.number(data + 5, 1, true)).arg(b.number(data + 6, 1, true), 2, 10, QLatin1Char('0')),
                    data + 5, 2, s);
            static const QStringList units{QStringLiteral("no units"), QStringLiteral("dots per inch"),
                                           QStringLiteral("dots per cm")};
            const quint64 unit = b.number(data + 7, 1, true);
            b.numberField(QStringLiteral("Units"), data + 7, 1, true, s, false, units.value(int(unit)));
            b.numberField(QStringLiteral("XDensity"), data + 8, 2, true, s);
            b.numberField(QStringLiteral("YDensity"), data + 10, 2, true, s);
            b.numberField(QStringLiteral("XThumbnail"), data + 12, 1, true, s);
            b.numberField(QStringLiteral("YThumbnail"), data + 13, 1, true, s);
            if (end > data + 14)
                b.bytesField(QStringLiteral("Thumbnail"), data + 14, end - data - 14, s);
        } else if (marker == 0xE1 && b.bytes(data, 6) == QByteArray("Exif\0\0", 6)) {
            b.textField(QStringLiteral("Identifier"), data, 6, s);
            parseTiff(b, data + 6, end, s);
        } else if ((marker >= 0xC0 && marker <= 0xCF) && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            b.numberField(QStringLiteral("Precision"), data, 1, true, s);
            b.numberField(QStringLiteral("Height"), data + 1, 2, true, s);
            b.numberField(QStringLiteral("Width"), data + 3, 2, true, s);
            const int components = int(b.numberField(QStringLiteral("Components"), data + 5, 1, true, s));
            for (int c = 0; c < components && data + 6 + c * 3 + 3 <= end; ++c) {
                const qint64 at = data + 6 + c * 3;
                b.field(QStringLiteral("Component %1").arg(c + 1), QStringLiteral("UInt8[3]"),
                        QStringLiteral("id %1, sampling %2x%3, table %4")
                            .arg(b.number(at, 1, true))
                            .arg(b.number(at + 1, 1, true) >> 4)
                            .arg(b.number(at + 1, 1, true) & 0xF)
                            .arg(b.number(at + 2, 1, true)),
                        at, 3, s);
            }
        } else if (marker == 0xFE) {
            b.textField(QStringLiteral("Comment"), data, end - data, s);
        } else if (marker == 0xDD) {
            b.numberField(QStringLiteral("Restart interval"), data, 2, true, s);
        } else if (end > data) {
            b.bytesField(QStringLiteral("Data"), data, end - data, s);
        }
        pos = end;
        if (marker == 0xDA) { // the compressed image data follows the scan header
            const qint64 stop = scanEnd(b, pos);
            if (stop > pos)
                b.section(QStringLiteral("Image data"), BinaryCategory::Data, pos, stop);
            pos = stop;
        }
    }
    return b.finish();
}

} // namespace wplus::binary
