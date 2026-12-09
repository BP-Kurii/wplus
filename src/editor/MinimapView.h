#pragma once

#include "editor/wplus_editor_export.h"

#include <QImage>
#include <QWidget>

namespace wplus {

class EditorView;

// Overview of the document beside the editor (like Visual Studio's map mode).
// Each logical line is a thin row of colored blocks instead of real text, so it
// is cheap to draw; the rendered lines are cached until the document changes or
// the minimap scrolls. If the document has more lines than fit, the minimap
// scrolls proportionally with the editor.
class WPLUS_EDITOR_EXPORT MinimapView : public QWidget
{
    Q_OBJECT

public:
    explicit MinimapView(EditorView *editor);

    static constexpr int kLineHeight = 2;

    // First document line shown at the top of the minimap.
    qint64 firstLine() const;
    // Document line at a y position inside the minimap.
    qint64 lineAt(int y) const;

    // The document changed: the cached image must be rebuilt.
    void invalidate();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void renderCache(qint64 first);
    void scrollEditorTo(int y);

    EditorView *m_editor;
    QImage m_cache;
    qint64 m_cacheFirst = -1;
    bool m_cacheValid = false;
};

} // namespace wplus
