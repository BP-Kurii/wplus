#include "BinaryTemplate.h"

#include "core/template/Interpreter.h"
#include "core/template/Parser.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace wplus {

BinaryTemplate::BinaryTemplate()
    : m_program(std::make_unique<bt::Program>())
{
}

BinaryTemplate::~BinaryTemplate() = default;

std::shared_ptr<const BinaryTemplate> BinaryTemplate::parse(const QString &source, const QString &fileName,
                                                            const IncludeReader &include, ParseError *error)
{
    std::shared_ptr<BinaryTemplate> result(new BinaryTemplate());
    bt::Program &program = *result->m_program;
    try {
        std::vector<bt::Token> tokens = bt::preprocess(source, fileName, include, &program.files);
        bt::parseProgram(program, std::move(tokens));
    } catch (const bt::SyntaxError &syntax) {
        if (error) {
            error->message = syntax.message;
            error->file = syntax.place.file >= 0 && syntax.place.file < program.files.size() ? program.files.at(syntax.place.file)
                                                                                           : fileName;
            error->line = syntax.place.line;
        }
        return nullptr;
    }
    std::tie(program.fileMask, program.idBytes) = readHeader(source);
    return result;
}

std::pair<QString, QString> BinaryTemplate::readHeader(const QString &source)
{
    // 010's header comment: "File Mask: *.zip" and "ID Bytes: 50 4B 03 04".
    const QString head = source.left(8192);
    static const QRegularExpression mask(QStringLiteral("File Mask:[ \\t]*([^\\r\\n]*)"));
    static const QRegularExpression id(QStringLiteral("ID Bytes:[ \\t]*([^\\r\\n]*)"));
    return {mask.match(head).captured(1).trimmed(), id.match(head).captured(1).trimmed()};
}

bool BinaryTemplate::matchesFileMask(const QString &mask, const QString &fileName)
{
    const QString name = QFileInfo(fileName).fileName();
    if (name.isEmpty())
        return false;
    static const QRegularExpression separators(QStringLiteral("[;,]"));
    for (QString pattern : mask.split(separators, Qt::SkipEmptyParts)) {
        pattern = pattern.trimmed();
        if (pattern.isEmpty() || pattern == QLatin1String("*") || pattern == QLatin1String("*.*"))
            continue; // a template for every file is never chosen by itself
        const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(pattern, QRegularExpression::UnanchoredWildcardConversion),
                                    QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch match = re.match(name);
        if (match.hasMatch() && match.capturedStart() == 0 && match.capturedLength() == name.size())
            return true;
    }
    return false;
}

bool BinaryTemplate::matchesIdBytes(const QString &idBytes, QByteArrayView head)
{
    for (const QString &alternative : idBytes.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        QString digits = alternative;
        digits.remove(QLatin1Char(' ')).remove(QLatin1Char('\t'));
        if (digits.isEmpty() || digits.size() % 2 != 0)
            continue;
        bool ok = true;
        bool matches = digits.size() / 2 <= head.size();
        for (qsizetype i = 0; ok && i < digits.size() / 2; ++i) {
            const QString pair = digits.mid(i * 2, 2);
            if (pair == QLatin1String("??"))
                continue;
            const uint value = pair.toUInt(&ok, 16);
            if (ok && matches && quint8(head[i]) != value)
                matches = false;
        }
        if (ok && matches)
            return true;
    }
    return false;
}

QString BinaryTemplate::fileName() const
{
    return m_program->files.value(0);
}

QStringList BinaryTemplate::typeNames() const
{
    return m_program->applicable;
}

QString BinaryTemplate::fileMask() const
{
    return m_program->fileMask;
}

QString BinaryTemplate::idBytes() const
{
    return m_program->idBytes;
}

TemplateResult BinaryTemplate::run(qint64 size, const Reader &read, const std::atomic_bool &cancelled,
                                   const TemplateRunOptions &options) const
{
    return bt::execute(*m_program, size, read, cancelled, options);
}

} // namespace wplus
