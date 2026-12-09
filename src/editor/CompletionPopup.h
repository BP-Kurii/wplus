#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QElapsedTimer>
#include <QFrame>

#include <vector>

class QListWidget;
class QTimer;

namespace wplus {

// The list of autocompletion suggestions below the caret. It never
// takes the keyboard focus: the editor keeps typing and forwards Up/Down,
// Enter, Tab and Escape to it.
class WPLUS_EDITOR_EXPORT CompletionPopup : public QFrame
{
    Q_OBJECT

public:
    explicit CompletionPopup(QWidget *editor);

    void setItems(const std::vector<CompletionItem> &items);
    int count() const;
    int currentIndex() const;
    void moveSelection(int delta); // wraps around at the ends
    QString label(int index) const;
    QString detail(int index) const;
    // The room a row leaves for its detail next to the whole label (0: none). A detail that
    // does not fit is shortened with "…"; in the current row it runs from right to left.
    static int detailRoom(const QFontMetrics &metrics, int rowWidth, const QString &label);
    bool currentDetailScrolls() const;
    int detailScroll() const { return m_scroll; }
    void advanceScrolling(qint64 elapsedMs); // the timer's step (tests call it with a time)

signals:
    void activated(int index); // double click

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    int rowWidth() const;
    void restartScrolling();

    QListWidget *m_list;
    QTimer *m_timer;
    QElapsedTimer m_clock;
    int m_scroll = 0;   // pixels the current row's detail has run
    int m_overflow = 0; // how far it runs (0: it fits)
};

} // namespace wplus
