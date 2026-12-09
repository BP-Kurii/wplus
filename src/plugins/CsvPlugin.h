#pragma once

#include <wplus/DataValue.h>
#include <wplus/PluginApi.h>

#include <QObject>

namespace wplus {

// Reading and writing CSV for Language > Convert To: with a header the rows
// become objects (the header's names as keys), without one arrays; numbers and true/false
// get their type ("01234" stays text). Writing: an array of objects gets a header with every
// key; nested values are written as JSON in their cell.
class CsvDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("csv"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
};

// Separated values: *.csv, *.tsv, *.tab, *.psv and text that looks like them. Each
// column in its own color; with View > Format Automatically the columns are aligned (a
// BlockDecoration of kind Columns) with the header row on top.
class CsvFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("csv"); }
    QString formatName() const override { return QStringLiteral("CSV"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    StructureTree analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const override;
    QString path(const StructureTree &, int, const std::function<QByteArray(qint64, qint64)> &) const override { return {}; }
    void *extension(QByteArrayView name) override
    {
        return name == QByteArrayView(kDataConverterExtension) ? static_cast<DataConverter *>(&m_data) : nullptr;
    }

    static constexpr int kSampleRows = 20000; // rows that decide the column widths
    static constexpr int kMaxWidth = 80;      // characters of a column at most

private:
    CsvDataConverter m_data;
};

class CsvPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.csv"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;

private:
    PluginHost *m_host = nullptr;
    CsvFormat m_format;
};

} // namespace wplus
