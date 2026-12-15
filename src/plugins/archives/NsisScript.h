#pragma once

#include <QByteArray>
#include <QString>

namespace wplus::archives {

// The compiled script of an NSIS installer (its unpacked header): the instruction table
// ("entries": an opcode and 6 parameters, NSISBI 8), the strings with their codes for variables
// and shell folders, the sections and the callbacks. The original .nsi is not in the installer;
// decompile() writes an approximation of it. The header comes from the installer, so every
// offset is checked and recursion and output are limited.
class NsisScript
{
public:
    NsisScript(QByteArray data, bool bi);

    bool valid() const;
    qsizetype count() const { return m_count; }
    bool unicode() const { return m_unicode; }
    // Parameter i of an entry; 0 is the opcode, 1.. the entry's parameters.
    quint32 parameter(qsizetype entry, int i) const;
    // A string of the script, its variables and folders as NSIS writes them ($INSTDIR ...).
    QString string(quint32 offset) const;

    // The script as NSIS source (UTF-8 with BOM, CRLF): sections, functions (callbacks by their
    // names, the others func_<address>), labels and variables named by number; instructions
    // that are not known are shown as comments with their numbers.
    QByteArray decompile() const;

    static constexpr quint32 kCreateDir = 11;
    static constexpr quint32 kExtractFile = 20;

private:
    QString string(quint32 offset, int depth) const;
    uint character(qsizetype &i) const;
    QString folder(uint b1, uint b2, int depth) const;
    quint32 header(qsizetype at) const;

    QByteArray m_header;
    int m_width;
    bool m_bi;
    qsizetype m_entries = 0;
    qsizetype m_count = 0;
    qsizetype m_strings = 0;
    bool m_unicode = false;
};

// NSIS's variable n as written in scripts: $0-$9, $R0-$R9, $INSTDIR ..., $var<n-32> (user variables).
QString nsisVariable(uint n);

} // namespace wplus::archives
