#pragma once

#include "ArchiveList.h"
#include "ExternalTools.h"

#include <QDialog>

#include <memory>
#include <utility>
#include <vector>

// The Information of the panel's context menu: what the list knows about an
// entry (or a folder) and the archive, as label/value rows.
namespace wplus::archives {

struct InfoRow
{
    QString label;
    QString value;
};

struct ArchiveFacts
{
    QString name;        // the archive's file name
    qint64 size = 0;     // of the archive file
};

// A file (entry >= 0) or a folder (its path, entry -1 when it is only seen in paths).
// `tools`: the installed unpacking programs (whether and how a file we cannot unpack can be).
std::vector<InfoRow> entryInformation(const ArchiveListing &listing, int entry, const QString &folderPath,
                                      const std::vector<ExternalTool> &tools);
std::vector<InfoRow> archiveInformation(const ArchiveListing &listing, const ArchiveFacts &facts);

// The dialog: the entry's rows and the archive's below; values can be selected and copied.
class ArchiveInfoDialog : public QDialog
{
public:
    ArchiveInfoDialog(const QString &title, const std::vector<InfoRow> &entry, const std::vector<InfoRow> &archive, QWidget *parent);
};

} // namespace wplus::archives
