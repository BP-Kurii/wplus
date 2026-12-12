#pragma once

// Which entries of a repository's own git configuration would start a program while git only
// reads (status, diff, show, blame, log). Header-only and QtCore-only, shared by w+'s Git menu
// and the assistant plugin's git tools. A repository from a download or an archive can name
// programs in its .git/config that git starts as soon as anyone reads the repository.
//
// Use: run `git config --show-scope --includes --get-regexp <kUnsafeGitConfigPattern>` in the
// repository (exit code 129 means git is too old for --show-scope: run it with --local instead
// of --show-scope) and give its output to unsafeGitConfigKeys(). Exit code 1 means no entries.

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QStringList>

namespace wplus {

inline constexpr char kUnsafeGitConfigPattern[] =
    "^(core\\.fsmonitor|diff\\.external|diff\\..+\\.(textconv|command)|filter\\..+\\.(clean|smudge|process)|gpg\\.program|"
    "gpg\\..+\\.program)$";

// The keys of the output's entries that come from the repository's own configuration (scopes
// local and worktree). A core.fsmonitor that is only true/false uses git's own monitor and
// starts nothing. Lines without a scope (older git with --local) count as the repository's own.
inline QStringList unsafeGitConfigKeys(const QByteArray &output)
{
    static const QSet<QString> booleans{QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("yes"), QStringLiteral("no"),
                                        QStringLiteral("on"),   QStringLiteral("off"),   QStringLiteral("1"),   QStringLiteral("0"),
                                        QString()};
    QStringList keys;
    for (const QByteArray &raw : output.split('\n')) {
        QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty())
            continue;
        if (const qsizetype tab = line.indexOf(QLatin1Char('\t')); tab >= 0) {
            const QString scope = line.left(tab);
            if (scope != QLatin1String("local") && scope != QLatin1String("worktree"))
                continue; // the user's own (global, system) or the command line's
            line = line.mid(tab + 1);
        }
        const qsizetype space = line.indexOf(QLatin1Char(' '));
        const QString key = (space < 0 ? line : line.left(space)).toLower();
        const QString value = space < 0 ? QString() : line.mid(space + 1).trimmed();
        if (key == QLatin1String("core.fsmonitor") && booleans.contains(value.toLower()))
            continue;
        if (!keys.contains(key))
            keys << key;
    }
    return keys;
}

} // namespace wplus
