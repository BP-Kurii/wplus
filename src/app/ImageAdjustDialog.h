#pragma once

#include "imageview/ImageService.h"

#include <QDialog>
#include <QPointer>

#include <functional>
#include <vector>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;

namespace wplus {

// Image > Adjust Picture: brightness, contrast, colors, local tone, sharpening and
// repairs of the picture shown, live while the sliders move. Only the view changes, never the
// document's bytes. Not modal; follows the picture it was opened for.
class ImageAdjustDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ImageAdjustDialog(QWidget *parent = nullptr);

    // The view adjusted (its current values are shown); nullptr disables the controls.
    void setView(ImageView *view);
    ImageView *view() const { return m_view; }

    // The view's values shown again (changed elsewhere: the Image menu's rotate/mirror commands).
    void reload();
    // The value of a row by its object name (tests).
    void setValue(const QString &name, double value);

private:
    struct Row
    {
        QSlider *slider;
        QDoubleSpinBox *box;
        double ImageAdjustments::*member;
        double scale;
    };
    QWidget *row(const QString &name, double ImageAdjustments::*member, double minimum, double maximum, int decimals);
    void load();
    void apply();
    void turn(int degrees);

    QPointer<ImageView> m_view;
    std::vector<Row> m_rows;
    QCheckBox *m_original;
    QCheckBox *m_threshold;
    QCheckBox *m_flipH;
    QCheckBox *m_flipV;
    QLabel *m_angle;
    int m_rotation = 0;
    bool m_loading = false;
};

} // namespace wplus
