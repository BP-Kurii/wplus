#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace wplus {

namespace bt {
struct Program;
}

// One part a template found: a struct (section) or a value (field).
struct TemplateNode
{
    qint64 start = 0;
    qint64 end = 0;
    QString name;
    QString type;     // fields: as binary formats name them ("UInt32 LE", "Int8", "Float64 BE",
                      // "char[12]", "Bits 3"), so the data inspector can edit numbers
    QString typeName; // the template's own name of the type ("DWORD", "struct HEADER")
    QString value;    // fields: the value as text (enum names, format=hex, read=...)
    QString comment;  // the comment attribute
    bool field = false;
    int parent = -1;  // index into TemplateResult::nodes; parents come before children
};

// A value computed by a template (the last top-level expression, for the calculator).
struct TemplateValue
{
    enum class Kind { None, Int, Float, String };
    Kind kind = Kind::None;
    qint64 i = 0;
    bool isUnsigned = false;
    double f = 0;
    QByteArray s;
};

struct TemplateResult
{
    std::vector<TemplateNode> nodes; // sorted by start, parents before children
    QStringList output;              // Printf, Warning, MessageBox, ...
    QString error;                   // empty: ran to the end (or Exit)
    QString errorFile;               // the template or an #include
    int errorLine = 0;
    bool bigEndian = false;          // the byte order when it ended
    bool complete = true;            // false: a limit (parts, steps) stopped it early
    bool cancelled = false;
    TemplateValue last; // with TemplateRunOptions::lastValue: the last top-level expression's value
};

struct TemplateRunOptions
{
    qint64 start = 0;      // where reading begins (FTell() at the start)
    QString type;          // empty: the whole template; else one variable of this type at `start`
    bool bigEndian = false;
    bool alignFields = false; // C layout: fields aligned to their size (#pragma pack honored); 010 packs
    int pointerSize = 8;      // `T *p` in C headers
    QString fileName;         // GetFileName()
    qint64 maxSteps = 50'000'000;
    size_t maxNodes = 200'000;
    bool lastValue = false; // keep the value of each top-level expression statement (TemplateResult::last)
};

// 010 Editor binary templates (.bt) and C declarations: a template is a small program
// whose variable declarations read the file at the current position. This runs a subset of the
// language: structs/unions/enums/typedefs with parameters, arrays, bitfields, strings,
// attributes (format, comment, name, read, hidden), local variables, if/while/for/do/switch,
// functions, expressions and the common built-in functions (FTell, FSeek, ReadUInt, Printf, ...).
// It only reads: functions that write, open files or run programs are not there. It runs with a
// step limit and checks `cancelled`, so a template cannot hang or change anything.
class WPLUS_CORE_EXPORT BinaryTemplate
{
public:
    // The text of an #include (by its name as written and the file that includes it); nullopt: not found.
    using IncludeReader = std::function<std::optional<QString>(const QString &name, const QString &fromFile)>;
    using Reader = std::function<QByteArray(qint64, qint64)>;

    struct ParseError
    {
        QString message;
        QString file;
        int line = 0;
    };

    // nullptr and `error` if the template cannot be read.
    static std::shared_ptr<const BinaryTemplate> parse(const QString &source, const QString &fileName,
                                                       const IncludeReader &include = {}, ParseError *error = nullptr);
    ~BinaryTemplate();
    BinaryTemplate(const BinaryTemplate &) = delete;
    BinaryTemplate &operator=(const BinaryTemplate &) = delete;

    QString fileName() const;
    // The structs, unions, enums and typedefs one can apply at an offset (in the order written).
    QStringList typeNames() const;
    // From the header comment of 010's templates: "File Mask: *.zip;*.jar", "ID Bytes: 50 4B".
    QString fileMask() const;
    QString idBytes() const;

    // The same two lines read from a template's text without parsing it (finding templates by
    // file): {file mask, ID bytes}.
    static std::pair<QString, QString> readHeader(const QString &source);
    // "*.zip;*.jar" (also ',' between): whether the file name matches one of them (case ignored).
    static bool matchesFileMask(const QString &mask, const QString &fileName);
    // "50 4B 03 04" (also "504B0304", "??" for any byte, ',' between alternatives): whether the
    // file starts like that. False for an empty or unreadable text.
    static bool matchesIdBytes(const QString &idBytes, QByteArrayView head);

    // Runs the template over a file of `size` bytes. Thread-safe (one template, many runs).
    TemplateResult run(qint64 size, const Reader &read, const std::atomic_bool &cancelled,
                       const TemplateRunOptions &options = {}) const;

private:
    BinaryTemplate();
    std::unique_ptr<bt::Program> m_program;
};

} // namespace wplus
