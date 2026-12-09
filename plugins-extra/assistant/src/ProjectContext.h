#pragma once

#include <QString>
#include <QStringList>

#include <vector>

namespace assistant {

// A file with instructions for AI agents: CLAUDE.md, AGENTS.md, GEMINI.md.
struct ContextFile
{
    QString path;
    QString text;
    bool shortened = false; // longer than the limit: only its start
};

struct ContextOptions
{
    QStringList names{QStringLiteral("CLAUDE.md"), QStringLiteral("CLAUDE.local.md"), QStringLiteral(".claude/CLAUDE.md"),
                      QStringLiteral("AGENTS.md"), QStringLiteral("GEMINI.md")};
    QString homeFolder;          // ~/.claude/CLAUDE.md is the user's own (like Claude Code); empty: none
    qint64 maxFileBytes = 64 * 1024;
    qint64 maxTotalBytes = 256 * 1024;
};

// The files of `folder` and every folder above it, the outermost first (as Claude Code reads
// CLAUDE.md), the user's own before them all.
std::vector<ContextFile> findContextFiles(const QString &folder, const ContextOptions &options = {});

// What the editor shows: sent with a question when the user wants it.
struct EditorInfo
{
    QString filePath;    // empty for an unsaved document
    QString displayName;
    QString language;    // the format id: "markdown", "cpp", ...
    QString selection;   // the selected text
    QString document;    // the whole text, when it is sent
    bool documentShortened = false;
};

// The system prompt: who answers where, the user's own addition, the context files.
// It does not change while a chat goes on (Claude caches it).
QString systemPrompt(const QString &uiLanguage, const QString &userAddition, const std::vector<ContextFile> &files);

// The question with what the editor shows before it.
QString questionWithEditor(const QString &question, const EditorInfo &editor);

// The first fenced code block of an answer ("```cpp ... ```"), else the whole answer.
QString insertableText(const QString &answer);
// The fenced code blocks of an answer, in order.
QStringList codeBlocks(const QString &answer);
// How much of `original` is still in `proposal`: the share of its non-empty lines (without the
// white space around them) found there, 0..1.
double lineOverlap(const QString &original, const QString &proposal);
// `proposal` ending in a line break exactly when `original` does (else the last line differs).
QString withTrailingBreakOf(const QString &original, QString proposal);
// The answer's new version of `original`: its largest code block when it holds most of the
// original's lines ("comment the variables", "fix the bug"); empty when it is something else.
QString revisedVersion(const QString &original, const QString &answer);

} // namespace assistant
