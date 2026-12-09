#include "ImageAdjustDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include <cmath>

namespace wplus {

ImageAdjustDialog::ImageAdjustDialog(QWidget *parent)
    : QDialog(parent)
    , m_original(new QCheckBox(tr("Show the &original"), this))
    , m_threshold(new QCheckBox(tr("&Black and white at"), this))
    , m_flipH(new QCheckBox(tr("Mirror &horizontally"), this))
    , m_flipV(new QCheckBox(tr("Mirror &vertically"), this))
    , m_angle(new QLabel(this))
{
    setWindowTitle(tr("Adjust Picture"));
    setObjectName(QStringLiteral("imageAdjustDialog"));

    auto *light = new QGroupBox(tr("Light and color"), this);
    auto *lightForm = new QFormLayout(light);
    lightForm->addRow(tr("Brightness:"), row(QStringLiteral("brightness"), &ImageAdjustments::brightness, -1, 1, 2));
    lightForm->addRow(tr("Contrast:"), row(QStringLiteral("contrast"), &ImageAdjustments::contrast, 0, 4, 2));
    lightForm->addRow(tr("Gamma:"), row(QStringLiteral("gamma"), &ImageAdjustments::gamma, 0.1, 10, 2));
    lightForm->addRow(tr("Saturation:"), row(QStringLiteral("saturation"), &ImageAdjustments::saturation, 0, 4, 2));
    lightForm->addRow(tr("Hue (degrees):"), row(QStringLiteral("hue"), &ImageAdjustments::hue, -180, 180, 0));
    lightForm->addRow(tr("Lift shadows:"), row(QStringLiteral("shadows"), &ImageAdjustments::shadows, 0, 1, 2));
    lightForm->addRow(tr("Hold back highlights:"), row(QStringLiteral("highlights"), &ImageAdjustments::highlights, 0, 1, 2));
    auto *threshold = new QHBoxLayout;
    threshold->addWidget(m_threshold);
    threshold->addWidget(row(QStringLiteral("thresholdLevel"), &ImageAdjustments::thresholdLevel, 0, 1, 2), 1);
    lightForm->addRow(threshold);

    auto *detail = new QGroupBox(tr("Detail and repair"), this);
    auto *detailForm = new QFormLayout(detail);
    detailForm->addRow(tr("Sharpen:"), row(QStringLiteral("sharpen"), &ImageAdjustments::sharpen, 0, 5, 2));
    detailForm->addRow(tr("Sharpen radius (pixels):"), row(QStringLiteral("sharpenRadius"), &ImageAdjustments::sharpenRadius, 0.3, 10, 1));
    detailForm->addRow(tr("Reduce noise:"), row(QStringLiteral("denoise"), &ImageAdjustments::denoise, 0, 30, 1));
    detailForm->addRow(tr("Smooth compression blocks:"), row(QStringLiteral("deblock"), &ImageAdjustments::deblock, 0, 1, 2));
    detailForm->addRow(tr("Smooth ripples at edges:"), row(QStringLiteral("dering"), &ImageAdjustments::dering, 0, 1, 2));
    detailForm->addRow(tr("Smooth banded gradients:"), row(QStringLiteral("deband"), &ImageAdjustments::deband, 0, 1, 2));

    // Orientation: quarter turns and mirroring.
    auto *orientation = new QGroupBox(tr("Orientation"), this);
    auto *orientationLayout = new QHBoxLayout(orientation);
    auto *left = new QPushButton(tr("Rotate &Left"), orientation);
    left->setObjectName(QStringLiteral("imageAdjustRotateLeft"));
    auto *right = new QPushButton(tr("Rotate &Right"), orientation);
    right->setObjectName(QStringLiteral("imageAdjustRotateRight"));
    m_angle->setObjectName(QStringLiteral("imageAdjustAngle"));
    m_angle->setMinimumWidth(m_angle->fontMetrics().horizontalAdvance(QStringLiteral("270°")) + 8);
    m_flipH->setObjectName(QStringLiteral("imageAdjustFlipHorizontal"));
    m_flipV->setObjectName(QStringLiteral("imageAdjustFlipVertical"));
    orientationLayout->addWidget(left);
    orientationLayout->addWidget(right);
    orientationLayout->addWidget(m_angle);
    orientationLayout->addSpacing(12);
    orientationLayout->addWidget(m_flipH);
    orientationLayout->addWidget(m_flipV);
    orientationLayout->addStretch();
    connect(left, &QPushButton::clicked, this, [this] { turn(-90); });
    connect(right, &QPushButton::clicked, this, [this] { turn(90); });
    for (QCheckBox *box : {m_flipH, m_flipV})
        connect(box, &QCheckBox::toggled, this, &ImageAdjustDialog::apply);

    auto *note = new QLabel(tr("Only the view changes: the file and its bytes stay as they are."), this);
    note->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Reset)->setObjectName(QStringLiteral("imageAdjustReset"));
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this, [this] {
        if (!m_view)
            return;
        m_view->setAdjustments({});
        load();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    m_original->setObjectName(QStringLiteral("imageAdjustOriginal"));
    m_threshold->setObjectName(QStringLiteral("imageAdjustThreshold"));
    for (QCheckBox *box : {m_original, m_threshold})
        connect(box, &QCheckBox::toggled, this, &ImageAdjustDialog::apply);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(light);
    layout->addWidget(detail);
    layout->addWidget(orientation);
    layout->addWidget(m_original);
    layout->addWidget(note);
    layout->addWidget(buttons);
    setView(nullptr);
}

QWidget *ImageAdjustDialog::row(const QString &name, double ImageAdjustments::*member, double minimum, double maximum, int decimals)
{
    auto *widget = new QWidget(this);
    auto *layout = new QHBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    const double scale = std::pow(10.0, decimals);
    auto *slider = new QSlider(Qt::Horizontal, widget);
    slider->setObjectName(name);
    slider->setRange(int(std::lround(minimum * scale)), int(std::lround(maximum * scale)));
    slider->setMinimumWidth(200);
    auto *box = new QDoubleSpinBox(widget);
    box->setObjectName(name + QStringLiteral("Value"));
    box->setRange(minimum, maximum);
    box->setDecimals(decimals);
    box->setSingleStep(1.0 / scale);
    layout->addWidget(slider, 1);
    layout->addWidget(box);
    connect(slider, &QSlider::valueChanged, this, [this, box, scale](int value) {
        if (m_loading)
            return;
        const QSignalBlocker block(box);
        box->setValue(value / scale);
        apply();
    });
    connect(box, &QDoubleSpinBox::valueChanged, this, [this, slider, scale](double value) {
        if (m_loading)
            return;
        const QSignalBlocker block(slider);
        slider->setValue(int(std::lround(value * scale)));
        apply();
    });
    m_rows.push_back({slider, box, member, scale});
    return widget;
}

void ImageAdjustDialog::setView(ImageView *view)
{
    m_view = view;
    for (QWidget *child : findChildren<QWidget *>())
        if (!qobject_cast<QPushButton *>(child) && !qobject_cast<QDialogButtonBox *>(child))
            child->setEnabled(view != nullptr);
    load();
}

void ImageAdjustDialog::setValue(const QString &name, double value)
{
    if (auto *box = findChild<QDoubleSpinBox *>(name + QStringLiteral("Value")))
        box->setValue(value);
}

void ImageAdjustDialog::load()
{
    const ImageAdjustments values = m_view ? m_view->adjustments() : ImageAdjustments();
    m_loading = true;
    for (const Row &row : m_rows) {
        row.box->setValue(values.*row.member);
        row.slider->setValue(int(std::lround(values.*row.member * row.scale)));
    }
    {
        const QSignalBlocker a(m_original), b(m_threshold), c(m_flipH), d(m_flipV);
        m_original->setChecked(!values.enabled);
        m_threshold->setChecked(values.threshold);
        m_flipH->setChecked(values.flipHorizontal);
        m_flipV->setChecked(values.flipVertical);
    }
    m_rotation = values.rotation;
    m_angle->setText(QStringLiteral("%1°").arg(m_rotation));
    m_loading = false;
}

void ImageAdjustDialog::apply()
{
    if (m_loading || !m_view)
        return;
    ImageAdjustments values;
    for (const Row &row : m_rows)
        values.*row.member = row.box->value();
    values.enabled = !m_original->isChecked();
    values.threshold = m_threshold->isChecked();
    values.rotation = m_rotation;
    values.flipHorizontal = m_flipH->isChecked();
    values.flipVertical = m_flipV->isChecked();
    m_view->setAdjustments(values);
}

void ImageAdjustDialog::turn(int degrees)
{
    m_rotation = ((m_rotation + degrees) % 360 + 360) % 360;
    m_angle->setText(QStringLiteral("%1°").arg(m_rotation));
    apply();
}

void ImageAdjustDialog::reload()
{
    load();
}

} // namespace wplus
