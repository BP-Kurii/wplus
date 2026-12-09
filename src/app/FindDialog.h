#pragma once

#include "core/SearchJob.h"
#include "core/SearchPattern.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSettings;
class QTabBar;

namespace wplus {

// The Find / Replace / Find in Files dialog (non-modal, like Notepad++).
// It only collects input and emits requests; SearchController does the work.
// Search history and options are remembered in `storage`.
class FindDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Tab { Find, Replace, FindInFiles };

    FindDialog(QSettings &storage, QWidget *parent = nullptr);

    void showTab(Tab tab, const QString &searchText = {});
    Tab currentTab() const;

    SearchQuery query() const;
    QString replaceText() const;
    bool wrapAround() const;
    SearchJob::FileOptions fileOptions() const;

    void setStatus(const QString &text, bool isError = false);
    void setSearchRunning(bool running);
    // Adds the current inputs to the history lists (called when a search runs).
    void rememberInputs();

    // For tests.
    void setSearchText(const QString &text);
    void setReplaceText(const QString &text);
    void setMode(SearchQuery::Mode mode);
    // The options the dialog opens with when the last ones are not kept (preferences, Search).
    void setOptions(SearchQuery::Mode mode, bool matchCase, bool wholeWord, bool wrapAround);
    // How many entries the history lists keep.
    void setHistorySize(int size);
    void setDirectory(const QString &directory); // Find in Files: the folder to search

signals:
    void findNextRequested(bool forward);
    void countRequested();
    void findAllRequested();
    void bookmarkAllRequested(); // bookmarks the lines of all matches
    void replaceRequested();
    void replaceAllRequested();
    void findInFilesRequested();
    void replaceInFilesRequested();
    void cancelRequested();

private:
    void updateForTab();
    void updateForMode();
    void loadState();
    void saveState() const;

    QSettings &m_storage;
    QTabBar *m_tabs;
    QComboBox *m_find;
    QLabel *m_replaceLabel;
    QComboBox *m_replace;
    QLabel *m_directoryLabel;
    QComboBox *m_directory;
    QPushButton *m_browse;
    QLabel *m_filtersLabel;
    QComboBox *m_filters;
    QRadioButton *m_normal;
    QRadioButton *m_extended;
    QRadioButton *m_regex;
    QRadioButton *m_hex; // byte sequences: "FF D8 ?? E0"
    QRadioButton *m_structure; // JSONPath / XPath on the structure tree
    QCheckBox *m_matchCase;
    QCheckBox *m_wholeWord;
    QCheckBox *m_wrapAround;
    QCheckBox *m_recursive;
    QCheckBox *m_skipBinary;
    QPushButton *m_findNext;
    QPushButton *m_findPrevious;
    QPushButton *m_count;
    QPushButton *m_findAll;
    QPushButton *m_bookmarkAll;
    QPushButton *m_replaceOne;
    QPushButton *m_replaceAll;
    QPushButton *m_findInFiles;
    QPushButton *m_replaceInFiles;
    QPushButton *m_cancel;
    QLabel *m_status;
};

} // namespace wplus
