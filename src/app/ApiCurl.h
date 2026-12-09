#pragma once

#include "ApiDefinitions.h"

#include <QString>
#include <QStringList>

namespace wplus::ApiCurl {

// The result of reading a curl command.
struct ParseResult
{
    bool ok = false;
    ApiDefinition definition; // a new request (id, name from the URL)
    QStringList warnings;     // options w+ cannot use yet, or ignores
    QString error;            // when !ok
};

// Reads a curl command as copied from a browser or API documentation: bash quoting
// ('...', "...", $'...', \ line continuations), cmd quoting (^ escapes, ^ continuations,
// as in a browser's "Copy as cURL (cmd)") and PowerShell continuations (`).
ParseResult parse(const QString &command);

// True if the text looks like a curl command (e.g. in the clipboard).
bool looksLikeCurl(const QString &text);

// A bash curl command for a request as defined (placeholders such as {id} stay).
QString toCommand(const ApiDefinition &definition);

// The words of a command line with bash rules after cmd/PowerShell continuations and
// cmd ^ escapes are removed (for tests).
QStringList split(const QString &command, QString *error = nullptr);

} // namespace wplus::ApiCurl
