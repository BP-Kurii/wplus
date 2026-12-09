#pragma once

// What analysing a script collects line by line for the checks that need the whole file
//: programs called, labels, includes, macros.

#include <QHash>
#include <QSet>
#include <QString>

#include <vector>

namespace wplus::languages {

struct ScriptChecks
{
    struct Found
    {
        QString name;   // as matched (e.g. a program, a label, an include)
        qint64 offset;  // where it is in the document
        qint64 length;
        int rule = 0;   // which include rule
    };
    struct MacroUse
    {
        QString name;
        int arguments = 0;
        qint64 offset;
        qint64 length;
    };

    std::vector<Found> programs;
    QSet<QString> labels; // normalized
    std::vector<Found> labelUses;
    std::vector<Found> includes;
    QStringList includeDirs; // as written (!addincludedir)
    QHash<QString, int> macros; // normalized name -> number of parameters
    std::vector<MacroUse> macroUses;
};

} // namespace wplus::languages
