#pragma once

#include <QLabel>
#include <QTimer>

class QMenu;
class QSlider;

namespace wplus {

// Status bar zoom indicator ("100 %"): a single click opens a slider,
// a double click resets the zoom to 100 %.
class ZoomControl : public QLabel
{
    Q_OBJECT

public:
    ZoomControl(int minimum, int maximum, QWidget *parent = nullptr);

    void setZoom(int percent);

signals:
    void zoomRequested(int percent);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void showSlider();

    QTimer m_singleClick; // tells a single click from the first half of a double click
    QMenu *m_popup;
    QSlider *m_slider;
};

} // namespace wplus
