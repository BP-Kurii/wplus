#include "NsisScript.h"

#include "ArchiveInput.h"

#include <QHash>
#include <QMap>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <vector>

namespace wplus::archives {

namespace {

constexpr int kMaxDepth = 4;             // shell folders name registry values, which are strings again
constexpr qsizetype kMaxString = 8192;   // characters of one string
constexpr qsizetype kMaxOutput = 16 << 20;

// The instructions (NSIS 3 fileform.h, the same numbers in NSIS 2 and NSISBI).
enum Op : quint32 {
    Ret = 1, Nop, Abort, Quit, Call, UpdateText, Sleep, BringToFront, ChDetailsView, SetFileAttributes, CreateDir,
    IfFileExists, SetFlag, IfFlag, GetFlag, Rename, GetFullPathName, SearchPath, GetTempFileName, ExtractFile, DeleteFile,
    MessageBox, RmDir, StrLen, AssignVar, StrCmp, ReadEnvStr, IntCmp, IntOp, IntFmt, PushPop, FindWindow, SendMessage,
    IsWindow, GetDlgItem, SetCtlColors, LoadAndSetImage, CreateFont, ShowWindow, ShellExec, Execute, GetFileTime,
    GetDllVersion, RegisterDll, CreateShortcut, CopyFiles, Reboot, WriteIni, ReadIniStr, DelReg, WriteReg, ReadRegStr,
    RegEnum, FClose, FOpen, FPuts, FGets, FSeek, FindClose, FindNext, FindFirst, WriteUninstaller, Log, SectionSet,
    InstTypeSet, GetOsInfo, ReservedOpcode, LockWindow, FPutWs, FGetWs,
};

const char *const kOpNames[] = {
    "Invalid", "Return", "Nop", "Abort", "Quit", "Call", "DetailPrint", "Sleep", "BringToFront", "SetDetailsView",
    "SetFileAttributes", "CreateDirectory", "IfFileExists", "SetFlag", "IfFlag", "GetFlag", "Rename", "GetFullPathName",
    "SearchPath", "GetTempFileName", "File", "Delete", "MessageBox", "RMDir", "StrLen", "StrCpy", "StrCmp",
    "ReadEnvStr", "IntCmp", "IntOp", "IntFmt", "Push", "FindWindow", "SendMessage", "IsWindow", "GetDlgItem",
    "SetCtlColors", "SetBrandingImage", "CreateFont", "ShowWindow", "ExecShell", "Exec", "GetFileTime",
    "GetDLLVersion", "RegDLL", "CreateShortCut", "CopyFiles", "Reboot", "WriteINIStr", "ReadINIStr", "DeleteRegValue",
    "WriteRegStr", "ReadRegStr", "EnumRegKey", "FileClose", "FileOpen", "FileWrite", "FileRead", "FileSeek",
    "FindClose", "FindNext", "FindFirst", "WriteUninstaller", "LogText", "SectionSetText", "InstTypeSetText",
    "GetOSInfo", "Reserved", "LockWindow", "FileWriteUTF16LE", "FileReadUTF16LE",
};

const char *const kCallbacks[] = {".onInit",     ".onInstSuccess",      ".onInstFailed",    ".onUserAbort",
                                  ".onGUIInit",  ".onGUIEnd",           ".onMouseOverSection", ".onVerifyInstDir",
                                  ".onSelChange", ".onRebootFailed"};

QString rootKey(quint32 value)
{
    switch (value & 0x7FFFFFFF) {
    case 0: return value ? QStringLiteral("HKCR") : QStringLiteral("SHCTX");
    case 1: return QStringLiteral("HKCU");
    case 2: return QStringLiteral("HKLM");
    case 3: return QStringLiteral("HKU");
    case 4: return QStringLiteral("HKPD");
    case 5: return QStringLiteral("HKCC");
    case 6: return QStringLiteral("HKDD");
    default: return QStringLiteral("HKEY_0x%1").arg(value, 0, 16);
    }
}

// A string for a script: in quotes, with NSIS's escapes for quotes and control characters.
QString quoted(const QString &text)
{
    QString out = QStringLiteral("\"");
    for (const QChar c : text) {
        if (c == QLatin1Char('"'))
            out += QStringLiteral("$\\\"");
        else if (c == QLatin1Char('\r'))
            out += QStringLiteral("$\\r");
        else if (c == QLatin1Char('\n'))
            out += QStringLiteral("$\\n");
        else if (c == QLatin1Char('\t'))
            out += QStringLiteral("$\\t");
        else if (c.unicode() < 0x20)
            out += QStringLiteral("$\\x%1").arg(uint(c.unicode()), 2, 16, QLatin1Char('0'));
        else
            out += c;
    }
    return out + QLatin1Char('"');
}

} // namespace

QString nsisVariable(uint n)
{
    static const char *const kNames[] = {"CMDLINE", "INSTDIR", "OUTDIR", "EXEDIR", "LANGUAGE", "TEMP", "PLUGINSDIR",
                                         "EXEPATH", "EXEFILE", "HWNDPARENT", "_CLICK", "_OUTDIR"};
    if (n < 10)
        return QStringLiteral("$%1").arg(n);
    if (n < 20)
        return QStringLiteral("$R%1").arg(n - 10);
    if (n < 32)
        return QLatin1Char('$') + QLatin1String(kNames[n - 20]);
    return QStringLiteral("$var%1").arg(n - 32);
}

NsisScript::NsisScript(QByteArray data, bool bi)
    : m_header(std::move(data))
    , m_width(bi ? 36 : 28)
    , m_bi(bi)
{
    m_entries = qsizetype(header(4 + 2 * 8));
    m_count = qsizetype(header(4 + 2 * 8 + 4));
    m_strings = qsizetype(header(4 + 3 * 8));
    m_unicode = m_strings + 1 < m_header.size() && m_header[m_strings] == 0 && m_header[m_strings + 1] == 0;
}

quint32 NsisScript::header(qsizetype at) const
{
    return at >= 0 && at + 4 <= m_header.size() ? quint32(le(m_header, at, 4)) : 0;
}

bool NsisScript::valid() const
{
    return m_entries > 0 && m_strings > 0 && m_strings < m_header.size() && m_count >= 0
           && m_entries + qint64(m_count) * m_width <= m_header.size();
}

quint32 NsisScript::parameter(qsizetype entry, int i) const
{
    if (entry < 0 || entry >= m_count || i < 0 || 4 * i >= m_width)
        return 0;
    return header(m_entries + entry * m_width + 4 * i);
}

QString NsisScript::string(quint32 offset) const
{
    return string(offset, 0);
}

uint NsisScript::character(qsizetype &i) const // the next character (ANSI: byte, Unicode: UTF-16 unit); 0 at the end
{
    if (i < 0 || i + (m_unicode ? 1 : 0) >= m_header.size())
        return 0;
    const uint c = m_unicode ? uint(le(m_header, i, 2)) : uchar(m_header[i]);
    i += m_unicode ? 2 : 1;
    return c;
}

QString NsisScript::string(quint32 offset, int depth) const
{
    QString out;
    if (depth > kMaxDepth || qint64(offset) * (m_unicode ? 2 : 1) >= m_header.size() - m_strings)
        return out;
    qsizetype i = m_strings + qsizetype(offset) * (m_unicode ? 2 : 1);
    // The codes 1 (language string), 2 (shell folder), 3 (variable), 4 (skip: the next
    // character as it is); ANSI with two bytes after them (skip: one), Unicode with one unit
    // (its two bytes the same as in ANSI). Unicode forks of NSIS 2 used 0xE000-0xE003.
    constexpr uint lang = 1, shell = 2, var = 3, skip = 4;
    while (out.size() < kMaxString) {
        uint c = character(i);
        if (c == 0)
            break;
        if (m_unicode && c >= 0xE000 && c <= 0xE003)
            c = c == 0xE000 ? skip : c == 0xE001 ? var : c == 0xE002 ? shell : lang;
        if (c > skip) {
            out += m_unicode ? QChar(char16_t(c)) : QChar::fromLatin1(char(c));
            continue;
        }
        uint b1 = 0, b2 = 0;
        if (m_unicode) {
            const uint unit = character(i);
            if (c == skip) {
                out += QChar(char16_t(unit));
                continue;
            }
            b1 = unit & 0xFF;
            b2 = unit >> 8;
        } else {
            b1 = character(i);
            if (c == skip) {
                out += QChar::fromLatin1(char(b1));
                continue;
            }
            b2 = character(i);
        }
        if (c == var)
            out += nsisVariable((b1 & 0x7F) | ((b2 & 0x7F) << 7));
        else if (c == shell)
            out += folder(b1, b2, depth);
        else
            out += QStringLiteral("$(LSTR_%1)").arg((b1 & 0x7F) | ((b2 & 0x7F) << 7));
    }
    return out;
}

// Shell folders: two CSIDLs (all users, current user); with bit 7 a registry value (offset
// of its name in the strings) such as ProgramFilesDir, bit 6 for the 64-bit view.
QString NsisScript::folder(uint b1, uint b2, int depth) const
{
    if (b1 & 0x80) {
        const QString value = string(b1 & 0x3F, depth + 1);
        const QString suffix = b1 & 0x40 ? QStringLiteral("64") : QString();
        if (value == QLatin1String("ProgramFilesDir"))
            return QStringLiteral("$PROGRAMFILES") + suffix;
        if (value == QLatin1String("CommonFilesDir"))
            return QStringLiteral("$COMMONFILES") + suffix;
        return QLatin1Char('$') + value;
    }
    static const QHash<uint, QString> kFolders = {
        {0x02, "$SMPROGRAMS"}, {0x17, "$SMPROGRAMS"}, {0x03, "$PROGRAMFILES"}, {0x04, "$QUICKLAUNCH"},
        {0x05, "$DOCUMENTS"}, {0x2E, "$DOCUMENTS"}, {0x06, "$FAVORITES"}, {0x1F, "$FAVORITES"},
        {0x07, "$SMSTARTUP"}, {0x18, "$SMSTARTUP"}, {0x08, "$RECENT"}, {0x09, "$SENDTO"},
        {0x0A, "$COMMONFILES"}, {0x0B, "$STARTMENU"}, {0x16, "$STARTMENU"}, {0x0D, "$MUSIC"},
        {0x35, "$MUSIC"}, {0x0E, "$VIDEOS"}, {0x37, "$VIDEOS"}, {0x10, "$DESKTOP"}, {0x19, "$DESKTOP"},
        {0x13, "$NETHOOD"}, {0x14, "$FONTS"}, {0x15, "$TEMPLATES"}, {0x2D, "$TEMPLATES"},
        {0x1A, "$APPDATA"}, {0x23, "$APPDATA"}, {0x1B, "$PRINTHOOD"}, {0x1C, "$LOCALAPPDATA"},
        {0x20, "$INTERNET_CACHE"}, {0x21, "$COOKIES"}, {0x22, "$HISTORY"}, {0x24, "$WINDIR"},
        {0x25, "$SYSDIR"}, {0x27, "$PICTURES"}, {0x36, "$PICTURES"}, {0x2F, "$ADMINTOOLS"},
        {0x30, "$ADMINTOOLS"}, {0x38, "$RESOURCES"}, {0x39, "$RESOURCES_LOCALIZED"}, {0x3B, "$CDBURN_AREA"}};
    for (const uint csidl : {b1, b2})
        if (const auto it = kFolders.constFind(csidl); it != kFolders.cend())
            return *it;
    return QStringLiteral("$SHELL%1").arg(b1);
}

QByteArray NsisScript::decompile() const
{
    if (!valid())
        return {};
    const auto p = [this](qsizetype e, int k) { return parameter(e, k); };
    const auto s = [this](quint32 v) { return quoted(string(v)); };
    const auto var = [](quint32 v) { return nsisVariable(v); };
    const auto inCode = [this](quint32 v) { return v > 0 && qsizetype(v) <= m_count; }; // jumps: address + 1

    // Sections: block 1 (name, install types, flags, code, code size, size in KB, name buffer).
    struct Section
    {
        QString name;
        qsizetype code = -1;
        qsizetype size = 0;
    };
    std::vector<Section> sections;
    const qsizetype sectionsAt = qsizetype(header(4 + 1 * 8));
    const qsizetype sectionCount = qsizetype(header(4 + 1 * 8 + 4));
    const qsizetype sectionWidth = 24 + 1024 * (m_unicode ? 2 : 1);
    if (sectionCount > 0 && sectionCount < 10000 && sectionsAt > 0 && sectionsAt + sectionCount * sectionWidth <= m_header.size()) {
        for (qsizetype i = 0; i < sectionCount; ++i) {
            const qsizetype at = sectionsAt + i * sectionWidth;
            const quint32 code = header(at + 12);
            const quint32 size = header(at + 16);
            if (code < quint32(m_count) && code + quint64(size) <= quint64(m_count))
                sections.push_back({string(header(at)), qsizetype(code), qsizetype(size)});
        }
    }
    // Callbacks after the blocks: root key, key, value, 3 background colors, 3 list colors and
    // the language table size, the license color; then the callbacks' addresses (-1: none).
    QMap<qsizetype, QString> functions;
    const qsizetype callbacksAt = 4 + 8 * 8 + 3 * 4 + 3 * 4 + 3 * 4 + 4;
    bool callbacksValid = callbacksAt + 10 * 4 <= m_entries;
    for (int i = 0; i < 10 && callbacksValid; ++i) {
        const qint32 at = qint32(header(callbacksAt + 4 * i));
        callbacksValid = at == -1 || (at >= 0 && at < m_count);
    }
    if (callbacksValid)
        for (int i = 0; i < 10; ++i)
            if (const qint32 at = qint32(header(callbacksAt + 4 * i)); at >= 0)
                functions.insert(at, QLatin1String(kCallbacks[i]));
    const quint32 installDirectory = callbacksValid ? header(callbacksAt + 10 * 4 + 33 * 4) : 0;

    // Calls, jumps and user variables.
    QSet<qsizetype> labels;
    QSet<uint> userVariables;
    const auto jump = [&](qsizetype e, int k) {
        if (inCode(p(e, k)))
            labels.insert(qsizetype(p(e, k)) - 1);
    };
    for (qsizetype e = 0; e < m_count; ++e) {
        switch (p(e, 0)) {
        case Call:
            if (inCode(p(e, 1)) && !functions.contains(qsizetype(p(e, 1)) - 1))
                functions.insert(qsizetype(p(e, 1)) - 1, QStringLiteral("func_%1").arg(p(e, 1) - 1));
            break;
        case Nop: jump(e, 1); break;
        case IfFileExists: jump(e, 2); jump(e, 3); break;
        case IfFlag: jump(e, 1); jump(e, 2); break;
        case MessageBox: jump(e, 4); jump(e, 6); break;
        case StrCmp: jump(e, 3); jump(e, 4); break;
        case IntCmp: jump(e, 3); jump(e, 4); jump(e, 5); break;
        case IsWindow: jump(e, 2); jump(e, 3); break;
        default: break;
        }
        // Output variables (first parameter) of the instructions that set one.
        switch (p(e, 0)) {
        case StrLen: case AssignVar: case ReadEnvStr: case IntOp: case IntFmt: case ReadIniStr: case ReadRegStr:
        case RegEnum: case FOpen: case GetFullPathName: case SearchPath: case GetTempFileName:
            if (p(e, 1) >= 32 && p(e, 1) < 32 + 100000)
                userVariables.insert(p(e, 1) - 32);
            break;
        default: break;
        }
    }
    // Code no section covers and no call names, after a Return: a function of its own (page
    // callbacks are not called by Call).
    QMap<qsizetype, int> sectionAt;
    for (int i = 0; i < int(sections.size()); ++i)
        sectionAt.insert(sections[size_t(i)].code, i);
    const auto inSection = [&](qsizetype e) {
        return std::any_of(sections.begin(), sections.end(), [e](const Section &x) { return e >= x.code && e < x.code + x.size; });
    };
    for (qsizetype e = 0; e + 1 < m_count; ++e)
        if (p(e, 0) == Ret && !labels.contains(e + 1) && !inSection(e + 1) && !functions.contains(e + 1))
            functions.insert(e + 1, QStringLiteral("func_%1").arg(e + 1));
    if (!inSection(0) && !functions.contains(0) && m_count > 0)
        functions.insert(0, QStringLiteral("func_0"));

    QString out;
    out += QStringLiteral("; Decompiled by w+ from the installer's compiled script (%1%2). The original .nsi is not in the\r\n"
                          "; installer: comments, defines, macros and includes are gone, variables, labels and functions\r\n"
                          "; are named by number, and plugin calls and pages are shown as compiled.\r\n\r\n")
               .arg(m_bi ? QStringLiteral("NSISBI") : QStringLiteral("NSIS"), m_unicode ? QStringLiteral(", Unicode") : QString());
    for (qsizetype e = 0; e < m_count; ++e)
        if (p(e, 0) == WriteUninstaller) {
            out += QStringLiteral("; The uninstaller (WriteUninstaller) has a script of its own; its sections and functions are not shown.\r\n\r\n");
            break;
        }
    out += m_unicode ? QStringLiteral("Unicode true\r\n") : QStringLiteral("Unicode false\r\n");
    if (const QString dir = string(installDirectory); installDirectory != 0 && !dir.isEmpty())
        out += QStringLiteral("InstallDir %1\r\n").arg(quoted(dir));
    if (!userVariables.isEmpty()) {
        QList<uint> list(userVariables.begin(), userVariables.end());
        std::sort(list.begin(), list.end());
        out += QStringLiteral("\r\n");
        for (const uint v : std::as_const(list))
            out += QStringLiteral("Var var%1\r\n").arg(v);
    }

    enum class Block { None, Function, Section };
    Block open = Block::None;
    const auto close = [&] {
        if (open == Block::Function)
            out += QStringLiteral("FunctionEnd\r\n");
        else if (open == Block::Section)
            out += QStringLiteral("SectionEnd\r\n");
        open = Block::None;
    };
    qsizetype blockEnd = -1;
    const auto label = [](quint32 v) { return QStringLiteral("label_%1").arg(v - 1); };
    const auto target = [&](quint32 v) { return inCode(v) ? label(v) : QStringLiteral("0"); };
    for (qsizetype e = 0; e < m_count && out.size() < kMaxOutput; ++e) {
        if (const auto s2 = sectionAt.constFind(e); s2 != sectionAt.cend()) {
            close();
            const Section &section = sections[size_t(*s2)];
            out += QStringLiteral("\r\nSection %1\r\n").arg(quoted(section.name));
            open = Block::Section;
            blockEnd = section.code + section.size;
        } else if (const auto f = functions.constFind(e); f != functions.cend() && !inSection(e)) {
            close();
            out += QStringLiteral("\r\nFunction %1\r\n").arg(*f);
            open = Block::Function;
            blockEnd = -1;
        }
        if (labels.contains(e))
            out += QStringLiteral("  label_%1:\r\n").arg(e);
        const quint32 op = p(e, 0);
        // The Return that ends every section and function is FunctionEnd/SectionEnd.
        const bool last = e + 1 == m_count || e + 1 == blockEnd || sectionAt.contains(e + 1)
                          || (functions.contains(e + 1) && !inSection(e + 1));
        if (op == Ret && last && !labels.contains(e))
            continue;
        QString line;
        switch (op) {
        case Ret: line = QStringLiteral("Return"); break;
        case Nop: line = p(e, 1) ? QStringLiteral("Goto %1").arg(target(p(e, 1))) : QStringLiteral("Nop"); break;
        case Abort: line = p(e, 1) ? QStringLiteral("Abort %1").arg(s(p(e, 1))) : QStringLiteral("Abort"); break;
        case Quit: line = QStringLiteral("Quit"); break;
        case Call:
            line = inCode(p(e, 1)) ? QStringLiteral("Call %1").arg(functions.value(qsizetype(p(e, 1)) - 1))
                                   : QStringLiteral("Call %1").arg(s(p(e, 2)));
            break;
        case UpdateText:
            line = p(e, 1) ? QStringLiteral("DetailPrint %1").arg(s(p(e, 1))) : QStringLiteral("SetDetailsPrint %1").arg(p(e, 2));
            break;
        case Sleep: line = QStringLiteral("Sleep %1").arg(s(p(e, 1))); break;
        case BringToFront: line = QStringLiteral("BringToFront"); break;
        case CreateDir:
            line = QStringLiteral("%1 %2").arg(p(e, 2) ? QStringLiteral("SetOutPath") : QStringLiteral("CreateDirectory"), s(p(e, 1)));
            break;
        case IfFileExists:
            line = QStringLiteral("IfFileExists %1 %2 %3").arg(s(p(e, 1)), target(p(e, 2)), target(p(e, 3)));
            break;
        case SetFlag: {
            static const QHash<quint32, QString> kFlags = {{0, "SetAutoClose"}, {2, "SetErrors"}, {4, "SetRebootFlag"},
                                                          {8, "SetSilent"}, {12, "SetRegView"}, {13, "SetDetailsPrint"}};
            const QString value = string(p(e, 2));
            if (p(e, 1) == 2)
                line = value == QLatin1String("0") ? QStringLiteral("ClearErrors") : QStringLiteral("SetErrors");
            else
                line = QStringLiteral("%1 %2").arg(kFlags.value(p(e, 1), QStringLiteral("SetFlag%1").arg(p(e, 1))), quoted(value));
            break;
        }
        case IfFlag: {
            static const QHash<quint32, QString> kIfs = {{2, "IfErrors"}, {3, "IfAbort"}, {4, "IfRebootFlag"}, {8, "IfSilent"}};
            line = QStringLiteral("%1 %2 %3")
                       .arg(kIfs.value(p(e, 3), QStringLiteral("IfFlag%1").arg(p(e, 3))), target(p(e, 1)), target(p(e, 2)));
            break;
        }
        case Rename: line = QStringLiteral("Rename %1 %2").arg(s(p(e, 1)), s(p(e, 2))); break;
        case ExtractFile: {
            const QString name = string(p(e, 2));
            line = QStringLiteral("File %1").arg(quoted(name.section(QLatin1Char('\\'), -1)));
            break;
        }
        case DeleteFile: line = QStringLiteral("Delete %1%2").arg(p(e, 2) & 4 ? QStringLiteral("/REBOOTOK ") : QString(), s(p(e, 1))); break;
        case MessageBox: {
            static const char *const kButtons[] = {"MB_OK", "MB_OKCANCEL", "MB_ABORTRETRYIGNORE", "MB_YESNOCANCEL", "MB_YESNO", "MB_RETRYCANCEL"};
            static const char *const kIcons[] = {"", "|MB_ICONSTOP", "|MB_ICONQUESTION", "|MB_ICONEXCLAMATION", "|MB_ICONINFORMATION"};
            const quint32 flags = p(e, 1);
            const QString style = (flags & 0xF) < 6 && (flags & ~0x7Fu) == 0 && ((flags >> 4) & 7) < 5
                                      ? QLatin1String(kButtons[flags & 0xF]) + QLatin1String(kIcons[(flags >> 4) & 7])
                                      : QStringLiteral("0x%1").arg(flags, 0, 16);
            line = QStringLiteral("MessageBox %1 %2").arg(style, s(p(e, 2)));
            static const char *const kIds[] = {"", "IDOK", "IDCANCEL", "IDABORT", "IDRETRY", "IDIGNORE", "IDYES", "IDNO"};
            if (p(e, 4) && p(e, 3) < 8)
                line += QStringLiteral(" %1 %2").arg(QLatin1String(kIds[p(e, 3)]), target(p(e, 4)));
            if (p(e, 6) && p(e, 5) < 8)
                line += QStringLiteral(" %1 %2").arg(QLatin1String(kIds[p(e, 5)]), target(p(e, 6)));
            break;
        }
        case RmDir:
            line = QStringLiteral("RMDir %1%2%3")
                       .arg(p(e, 2) & 1 ? QStringLiteral("/r ") : QString(), p(e, 2) & 4 ? QStringLiteral("/REBOOTOK ") : QString(), s(p(e, 1)));
            break;
        case StrLen: line = QStringLiteral("StrLen %1 %2").arg(var(p(e, 1)), s(p(e, 2))); break;
        case AssignVar:
            line = QStringLiteral("StrCpy %1 %2").arg(var(p(e, 1)), s(p(e, 2)));
            if (p(e, 3) || p(e, 4))
                line += QStringLiteral(" %1 %2").arg(s(p(e, 3)), s(p(e, 4)));
            break;
        case StrCmp:
            line = QStringLiteral("%1 %2 %3 %4 %5")
                       .arg(p(e, 5) ? QStringLiteral("StrCmpS") : QStringLiteral("StrCmp"), s(p(e, 1)), s(p(e, 2)), target(p(e, 3)), target(p(e, 4)));
            break;
        case ReadEnvStr:
            line = QStringLiteral("%1 %2 %3").arg(p(e, 3) ? QStringLiteral("ReadEnvStr") : QStringLiteral("ExpandEnvStrings"), var(p(e, 1)), s(p(e, 2)));
            break;
        case IntCmp:
            line = QStringLiteral("%1 %2 %3 %4 %5 %6")
                       .arg(p(e, 6) & 1 ? QStringLiteral("IntCmpU") : QStringLiteral("IntCmp"), s(p(e, 1)), s(p(e, 2)), target(p(e, 3)),
                            target(p(e, 4)), target(p(e, 5)));
            break;
        case IntOp: {
            static const char *const kOps[] = {"+", "-", "*", "/", "|", "&", "^", "!", "||", "&&", "%", "<<", ">>", ">>>"};
            const quint32 o = p(e, 4);
            line = QStringLiteral("IntOp %1 %2 %3").arg(var(p(e, 1)), s(p(e, 2)), o < 14 ? QLatin1String(kOps[o]) : QStringLiteral("?%1").arg(o));
            if (o != 7) // "!" has one operand
                line += QLatin1Char(' ') + s(p(e, 3));
            break;
        }
        case IntFmt: line = QStringLiteral("IntFmt %1 %2 %3").arg(var(p(e, 1)), s(p(e, 2)), s(p(e, 3))); break;
        case PushPop:
            if (p(e, 3))
                line = QStringLiteral("Exch %1").arg(p(e, 3));
            else if (p(e, 2))
                line = QStringLiteral("Pop %1").arg(var(p(e, 1)));
            else
                line = QStringLiteral("Push %1").arg(s(p(e, 1)));
            break;
        case ShellExec: line = QStringLiteral("ExecShell %1 %2 %3").arg(s(p(e, 1)), s(p(e, 2)), s(p(e, 3))); break;
        case Execute:
            line = QStringLiteral("%1 %2").arg(p(e, 3) ? QStringLiteral("ExecWait") : QStringLiteral("Exec"), s(p(e, 1)));
            if (p(e, 3) && qint32(p(e, 2)) >= 0 && p(e, 2) < 32 + 100000)
                line += QLatin1Char(' ') + var(p(e, 2));
            break;
        case RegisterDll: {
            const QString dll = string(p(e, 1));
            const QString function = string(p(e, 2));
            if (dll.startsWith(QLatin1String("$PLUGINSDIR\\")) && dll.endsWith(QLatin1String(".dll"), Qt::CaseInsensitive))
                line = QStringLiteral("%1::%2").arg(dll.mid(12, dll.size() - 16), function);
            else
                line = QStringLiteral("CallInstDLL %1 %2").arg(quoted(dll), function);
            break;
        }
        case CreateShortcut:
            line = QStringLiteral("CreateShortCut %1 %2 %3 %4").arg(s(p(e, 1)), s(p(e, 2)), s(p(e, 3)), s(p(e, 4)));
            break;
        case CopyFiles: line = QStringLiteral("CopyFiles %1 %2").arg(s(p(e, 1)), s(p(e, 2))); break;
        case Reboot: line = QStringLiteral("Reboot"); break;
        case WriteIni:
            if (!p(e, 2))
                line = QStringLiteral("DeleteINISec %1 %2").arg(s(p(e, 4)), s(p(e, 1)));
            else if (!p(e, 3))
                line = QStringLiteral("DeleteINIStr %1 %2 %3").arg(s(p(e, 4)), s(p(e, 1)), s(p(e, 2)));
            else
                line = QStringLiteral("WriteINIStr %1 %2 %3 %4").arg(s(p(e, 4)), s(p(e, 1)), s(p(e, 2)), s(p(e, 3)));
            break;
        case ReadIniStr: line = QStringLiteral("ReadINIStr %1 %2 %3 %4").arg(var(p(e, 1)), s(p(e, 4)), s(p(e, 2)), s(p(e, 3))); break;
        case DelReg:
            if (p(e, 5) & 1 || !p(e, 4))
                line = QStringLiteral("DeleteRegKey %1 %2").arg(rootKey(p(e, 2)), s(p(e, 3)));
            else
                line = QStringLiteral("DeleteRegValue %1 %2 %3").arg(rootKey(p(e, 2)), s(p(e, 3)), s(p(e, 4)));
            break;
        case WriteReg: {
            const quint32 type = p(e, 5);
            const QString name = type == 4 ? QStringLiteral("WriteRegDWORD")
                                 : type == 3 ? QStringLiteral("WriteRegBin")
                                 : p(e, 6) == 2 ? QStringLiteral("WriteRegExpandStr")
                                                : QStringLiteral("WriteRegStr");
            line = QStringLiteral("%1 %2 %3 %4 %5").arg(name, rootKey(p(e, 1)), s(p(e, 2)), s(p(e, 3)), type == 3 ? QStringLiteral("...") : s(p(e, 4)));
            break;
        }
        case ReadRegStr:
            line = QStringLiteral("%1 %2 %3 %4 %5")
                       .arg(p(e, 5) ? QStringLiteral("ReadRegDWORD") : QStringLiteral("ReadRegStr"), var(p(e, 1)), rootKey(p(e, 2)), s(p(e, 3)), s(p(e, 4)));
            break;
        case RegEnum:
            line = QStringLiteral("%1 %2 %3 %4 %5")
                       .arg(p(e, 5) ? QStringLiteral("EnumRegKey") : QStringLiteral("EnumRegValue"), var(p(e, 1)), rootKey(p(e, 2)), s(p(e, 3)), s(p(e, 4)));
            break;
        case FClose: line = QStringLiteral("FileClose %1").arg(var(p(e, 1))); break;
        case FOpen: {
            const quint32 access = p(e, 2) & 0xC0000000u;
            const QString mode = access == 0x80000000u ? QStringLiteral("r") : access == 0x40000000u ? QStringLiteral("w")
                                 : access == 0xC0000000u ? QStringLiteral("a") : QStringLiteral("0x%1").arg(p(e, 2), 0, 16);
            line = QStringLiteral("FileOpen %1 %2 %3").arg(var(p(e, 1)), s(p(e, 4)), mode);
            break;
        }
        case FPuts: case FPutWs: line = QStringLiteral("%1 %2 %3").arg(QLatin1String(kOpNames[op]), var(p(e, 1)), s(p(e, 2))); break;
        case FGets: case FGetWs: line = QStringLiteral("%1 %2 %3").arg(QLatin1String(kOpNames[op]), var(p(e, 1)), var(p(e, 2))); break;
        case FindClose: line = QStringLiteral("FindClose %1").arg(var(p(e, 1))); break;
        case FindNext: line = QStringLiteral("FindNext %1 %2").arg(var(p(e, 2)), var(p(e, 1))); break;
        case FindFirst: line = QStringLiteral("FindFirst %1 %2 %3").arg(var(p(e, 2)), var(p(e, 1)), s(p(e, 3))); break;
        case WriteUninstaller: line = QStringLiteral("WriteUninstaller %1").arg(s(p(e, 1))); break;
        default: {
            QStringList values;
            for (int k = 1; k < m_width / 4; ++k)
                values << QStringLiteral("0x%1").arg(p(e, k), 0, 16);
            const QString name = op < std::size(kOpNames) ? QLatin1String(kOpNames[op]) : QStringLiteral("opcode %1").arg(op);
            line = QStringLiteral("; %1 %2").arg(name, values.join(QLatin1Char(' ')));
            break;
        }
        }
        out += QStringLiteral("  ") + line + QStringLiteral("\r\n");
    }
    close();
    return QByteArray("\xEF\xBB\xBF") + out.toUtf8();
}

} // namespace wplus::archives
