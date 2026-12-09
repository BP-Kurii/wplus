#include "EditorTheme.h"

namespace wplus {

namespace {

QString colorName(const QColor &color)
{
    return color.alpha() == 255 ? color.name(QColor::HexRgb).toUpper() : color.name(QColor::HexArgb).toUpper();
}

} // namespace

void EditorTheme::forEachColor(const std::function<void(const QString &key, QColor &color)> &visit)
{
    const auto one = [&](const char *key, QColor &color) { visit(QLatin1String(key), color); };
    // Editor
    one("background", background);
    one("text", text);
    one("gutterBackground", gutterBackground);
    one("lineNumber", lineNumber);
    one("currentLineNumber", currentLineNumber);
    one("currentLine", currentLine);
    one("selection", selection);
    one("occurrence", occurrence);
    one("caret", caret);
    one("pageGuide", pageGuide);
    one("modifiedLine", modifiedLine);
    one("savedLine", savedLine);
    one("versionAdded", versionAdded);
    one("versionModified", versionModified);
    one("versionDeleted", versionDeleted);
    one("annotationRecent", annotationRecent);
    one("whitespace", whitespace);
    one("controlBackground", controlBackground);
    one("controlText", controlText);
    // Syntax
    one("key", key);
    one("string", string);
    one("number", number);
    one("boolean", boolean);
    one("null", null);
    one("punctuation", punctuation);
    one("comment", comment);
    one("section", section);
    one("tag", tag);
    one("attribute", attribute);
    one("invalid", invalid);
    one("keyword", keyword);
    one("type", type);
    one("builtin", builtin);
    one("program", program);
    one("variable", variable);
    one("directive", directive);
    one("label", label);
    one("operator", operatorColor);
    // Log files
    one("logError", logError);
    one("logWarning", logWarning);
    one("logInfo", logInfo);
    one("logDebug", logDebug);
    one("logTrace", logTrace);
    one("timestamp", timestamp);
    one("logErrorLine", logErrorLine);
    one("logWarningLine", logWarningLine);
    // Markdown and links
    one("heading", heading);
    one("link", link);
    one("linkHover", linkHover);
    one("linkHoverBackground", linkHoverBackground);
    one("markup", markup);
    one("quote", quote);
    one("code", code);
    one("codeBackground", codeBackground);
    one("rule", rule);
    // Hex view
    one("hexZero", hexZero);
    one("hexControl", hexControl);
    one("hexHigh", hexHigh);
    one("hexCaret", hexCaret);
    one("hexChanged", hexChanged);
    // Brackets and blocks
    for (size_t i = 0; i < bracketDepth.size(); ++i)
        visit(QStringLiteral("bracketDepth%1").arg(i + 1), bracketDepth[i]);
    one("bracket", bracket);
    one("blockBackground", blockBackground);
    one("blockBracket", blockBracket);
    one("foldMarker", foldMarker);
    one("foldPlaceholder", foldPlaceholder);
    one("foldPlaceholderText", foldPlaceholderText);
    // Marks
    one("error", error);
    one("warning", warning);
    one("hint", hint);
    one("spelling", spelling);
    one("grammar", grammar);
    one("hoverMark", hoverMark);
    one("bookmark", bookmark);
    one("note", note);
    one("noteBackground", noteBackground);
    one("notesColumn", notesColumn);
    one("noteBox", noteBox);
    for (size_t i = 0; i < highlight.size(); ++i)
        visit(QStringLiteral("highlight%1").arg(i + 1), highlight[i]);
    // Compare
    one("diffChanged", diffChanged);
    one("diffChangedWord", diffChangedWord);
    one("diffDeleted", diffDeleted);
    one("diffInserted", diffInserted);
    one("diffFiller", diffFiller);
    one("diffFillerHatch", diffFillerHatch);
    one("diffCurrent", diffCurrent);
    // Binary sections and their fields at the caret
    for (size_t i = 0; i < binarySection.size(); ++i)
        visit(QStringLiteral("binarySection%1").arg(i + 1), binarySection[i]);
    for (size_t i = 0; i < binaryField.size(); ++i)
        visit(QStringLiteral("binaryField%1").arg(i + 1), binaryField[i]);
}

void EditorTheme::forEachColor(const std::function<void(const QString &key, const QColor &color)> &visit) const
{
    const_cast<EditorTheme *>(this)->forEachColor([&visit](const QString &key, QColor &color) { visit(key, color); });
}

QColor EditorTheme::color(const QString &wanted) const
{
    QColor found;
    forEachColor([&](const QString &key, const QColor &color) {
        if (key == wanted)
            found = color;
    });
    return found;
}

bool EditorTheme::setColor(const QString &wanted, const QColor &value)
{
    bool done = false;
    if (!value.isValid())
        return false;
    forEachColor([&](const QString &key, QColor &color) {
        if (key == wanted) {
            color = value;
            done = true;
        }
    });
    return done;
}

QJsonObject EditorTheme::toJson(const EditorTheme &base) const
{
    QJsonObject colors;
    forEachColor([&](const QString &key, const QColor &color) {
        if (color != base.color(key))
            colors.insert(key, colorName(color));
    });
    return colors;
}

EditorTheme EditorTheme::fromJson(const QJsonObject &colors, const EditorTheme &base)
{
    EditorTheme theme = base;
    for (auto it = colors.begin(); it != colors.end(); ++it) {
        const QColor color = QColor::fromString(it.value().toString());
        if (color.isValid())
            theme.setColor(it.key(), color);
    }
    return theme;
}

EditorTheme EditorTheme::dark()
{
    // Dark, in the spirit of common dark editor themes: calm background, readable contrast.
    EditorTheme t;
    t.background = QColor::fromRgb(0x1E1E1E);
    t.text = QColor::fromRgb(0xD4D4D4);
    t.gutterBackground = QColor::fromRgb(0x252526);
    t.lineNumber = QColor::fromRgb(0x858585);
    t.currentLineNumber = QColor::fromRgb(0xC6C6C6);
    t.currentLine = QColor::fromRgb(0x2A2D2E);
    t.selection = QColor::fromRgb(0x264F78);
    t.occurrence = QColor::fromRgb(0x3A3D41);
    t.caret = QColor::fromRgb(0xAEAFAD);
    t.pageGuide = QColor(255, 255, 255, 50);
    t.modifiedLine = QColor::fromRgb(0xC79A3A);
    t.savedLine = QColor::fromRgb(0x587C0C);
    t.versionAdded = QColor::fromRgb(0x587C0C);
    t.versionModified = QColor::fromRgb(0x1B81A8);
    t.versionDeleted = QColor::fromRgb(0xC74E39);
    t.annotationRecent = QColor::fromRgb(0x8A6D1F);
    t.whitespace = QColor::fromRgb(0x6B6235);
    t.controlBackground = QColor::fromRgb(0xC8C8C8);
    t.controlText = QColor::fromRgb(0x1E1E1E);

    t.key = QColor::fromRgb(0x9CDCFE);
    t.string = QColor::fromRgb(0xCE9178);
    t.number = QColor::fromRgb(0xB5CEA8);
    t.boolean = QColor::fromRgb(0x569CD6);
    t.null = QColor::fromRgb(0x569CD6);
    t.punctuation = QColor::fromRgb(0xA0A0A0);
    t.comment = QColor::fromRgb(0x6A9955);
    t.section = QColor::fromRgb(0xC586C0);
    t.tag = QColor::fromRgb(0x569CD6);
    t.attribute = QColor::fromRgb(0x9CDCFE);
    t.invalid = QColor::fromRgb(0xF44747);
    t.keyword = QColor::fromRgb(0x569CD6);
    t.type = QColor::fromRgb(0x4EC9B0);
    t.builtin = QColor::fromRgb(0x6FA3F7);
    t.program = QColor::fromRgb(0x4FC8E8);
    t.variable = QColor::fromRgb(0x9CDCFE);
    t.directive = QColor::fromRgb(0xC586C0);
    t.label = QColor::fromRgb(0xC5A3FF);
    t.operatorColor = QColor::fromRgb(0xD4D4D4);
    t.logError = QColor::fromRgb(0xF48771);
    t.logWarning = QColor::fromRgb(0xE5C07B);
    t.logInfo = QColor::fromRgb(0x89D185);
    t.logDebug = QColor::fromRgb(0x9DA5F4);
    t.logTrace = QColor::fromRgb(0x8A8A8A);
    t.timestamp = QColor::fromRgb(0x8B949E);
    t.logErrorLine = QColor::fromRgb(0x3A2222);
    t.logWarningLine = QColor::fromRgb(0x36301E);

    t.heading = QColor::fromRgb(0x6CB6FF);
    t.link = QColor::fromRgb(0x4FA3F7);
    t.linkHover = QColor::fromRgb(0x82C0FF);
    t.linkHoverBackground = QColor::fromRgb(0x1F3550);
    t.markup = QColor::fromRgb(0x6E6E6E);
    t.quote = QColor::fromRgb(0xA0A8B0);
    t.code = QColor::fromRgb(0xE79A85);
    t.codeBackground = QColor::fromRgb(0x2D2D2D);
    t.rule = QColor::fromRgb(0x3E4348);

    t.hexZero = QColor::fromRgb(0x5A5A5A);
    t.hexControl = QColor::fromRgb(0x6FA8E8);
    t.hexHigh = QColor::fromRgb(0xC39BD3);
    t.hexCaret = QColor::fromRgb(0x3874D8);
    t.hexChanged = QColor::fromRgb(0xF0864A);

    t.bracketDepth = {QColor::fromRgb(0xFFD700), QColor::fromRgb(0xDA70D6), QColor::fromRgb(0x179FFF)};
    t.bracket = QColor::fromRgb(0xD4D4D4);
    t.blockBackground = QColor::fromRgb(0x252A33);
    t.blockBracket = QColor::fromRgb(0x3B4A66);
    t.foldMarker = QColor::fromRgb(0x858585);
    t.foldPlaceholder = QColor::fromRgb(0x3A3A3A);
    t.foldPlaceholderText = QColor::fromRgb(0xB0B0B0);

    t.error = QColor::fromRgb(0xF14C4C);
    t.warning = QColor::fromRgb(0xCCA700);
    t.hint = QColor::fromRgb(0x75BEFF);
    t.spelling = QColor::fromRgb(0xF14C4C);
    t.grammar = QColor::fromRgb(0x4FA3F7);
    t.hoverMark = QColor::fromRgb(0x4A4128);
    t.bookmark = QColor::fromRgb(0x4FA3F7);
    t.note = QColor::fromRgb(0x4F9BFF);
    t.noteBackground = QColor::fromRgb(0x203A5C);
    t.notesColumn = QColor::fromRgb(0x1B1D21);
    t.noteBox = QColor::fromRgb(0x2A2D33);
    t.highlight = {QColor::fromRgb(0x1F5A6B), QColor::fromRgb(0x6B4A1F), QColor::fromRgb(0x5E5A1A), QColor::fromRgb(0x4D3966),
                   QColor::fromRgb(0x3A5C2A)};

    t.diffChanged = QColor::fromRgb(0x3B3A22);
    t.diffChangedWord = QColor::fromRgb(0x6B5B1E);
    t.diffDeleted = QColor::fromRgb(0x4B2626);
    t.diffInserted = QColor::fromRgb(0x23402A);
    t.diffFiller = QColor::fromRgb(0x2A2A2A);
    t.diffFillerHatch = QColor::fromRgb(0x3A3A3A);
    t.diffCurrent = QColor::fromRgb(0x4FA3F7);

    t.binarySection = {QColor::fromRgb(0x4A2B29), QColor::fromRgb(0x24364D), QColor::fromRgb(0x4A4524), QColor::fromRgb(0x3A2E4D),
                       QColor::fromRgb(0x264026), QColor::fromRgb(0x4D3624), QColor::fromRgb(0x333333), QColor::fromRgb(0x214340)};
    t.binaryField = {QColor::fromRgb(0x8C4A44), QColor::fromRgb(0x3D6799), QColor::fromRgb(0x8C7F2E), QColor::fromRgb(0x6A4E99),
                     QColor::fromRgb(0x3F803F), QColor::fromRgb(0x99663D), QColor::fromRgb(0x5E5E5E), QColor::fromRgb(0x3A807A)};
    return t;
}

} // namespace wplus
