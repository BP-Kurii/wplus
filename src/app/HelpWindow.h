#pragma once

#include "editor/EditorTheme.h"

#include <QMainWindow>
#include <QPointer>
#include <functional>
#include <memory>
#include <vector>

class QAction;
class QLineEdit;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

class Document;
class EditorView;
class FormatPlugin;

// Help > User Manual: the Markdown manual in a window of its own. Left the chapters with their
// headings (or the hits of a search through the whole manual), right one EditorView, always in
// the reading view. Links to other pages of the manual open in the same view (Back/Forward like
// a browser); web links and other files go to the main window.
class HelpWindow : public QMainWindow
{
    Q_OBJECT

public:
    struct Hooks
    {
        std::function<FormatPlugin *(const QString &path, const QByteArray &head)> formatFor;
        // Settings, zoom, theme and the formats of code blocks for a new view.
        std::function<void(EditorView *)> prepare;
        // A web link (asked first if unusual) or a file outside the manual.
        std::function<void(const QUrl &)> openElsewhere;
    };

    // One heading of a page: its level (1-6), text and line.
    struct Heading
    {
        int level = 1;
        QString text;
        qint64 line = 0;
    };
    struct Page
    {
        QString path;
        QString title;
        std::vector<Heading> headings;
        // The chapter above, from the page's first line ("[w+ manual](README.md) › [Views](views.md) ›
        // Title"): the last page it links to; empty below the start page.
        QString parent;
    };
    // A search hit: page index, line, byte range in the file.
    struct Hit
    {
        int page = 0;
        qint64 line = 0;
        qint64 start = 0;
        qint64 end = 0;
        QString text;
    };

    HelpWindow(const QString &folder, Hooks hooks, QWidget *parent = nullptr);
    ~HelpWindow() override;

    // The page (a path in the manual's folder) at a heading ("#usage" without '#') or a line.
    bool showPage(const QString &path, const QString &heading = {}, qint64 line = -1);
    void setTheme(const EditorTheme &theme);
    void reapply(); // settings changed: the view gets them again through Hooks::prepare

    // The pages in the order of README.md's links (README itself first).
    static std::vector<Page> readPages(const QString &folder);
    static std::vector<Heading> headingsOf(const QByteArray &text);
    // The breadcrumb's last link before the title, or empty.
    static QString parentOf(const QByteArray &text);
    std::vector<Hit> search(const QString &text) const;

    // For tests.
    EditorView *view() const { return m_view; }
    QString currentPath() const { return m_path; }
    QTreeWidget *contents() const { return m_contents; }
    QTreeWidget *results() const { return m_results; }
    QLineEdit *searchField() const { return m_search; }

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    struct Place
    {
        QString path;
        qint64 line = 0;
    };
    void buildContents();
    void runSearch();
    void openLink(const QUrl &url);
    void goBack();
    void goForward();
    Place here() const;
    void updateNavigation();
    void selectInContents();

    QString m_folder;
    Hooks m_hooks;
    std::vector<Page> m_pages;
    QString m_path;
    QPointer<EditorView> m_view;
    EditorTheme m_theme;
    QStackedWidget *m_left = nullptr;
    QTreeWidget *m_contents = nullptr;
    QTreeWidget *m_results = nullptr;
    QLineEdit *m_search = nullptr;
    QWidget *m_viewHolder = nullptr;
    QAction *m_back = nullptr;
    QAction *m_forward = nullptr;
    std::vector<Place> m_backStack;
    std::vector<Place> m_forwardStack;
    bool m_navigating = false;
};

} // namespace wplus
