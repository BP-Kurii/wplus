#pragma once

#include "editor/wplus_editor_export.h"

#include <QColor>
#include <QDialog>
#include <QToolButton>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QLineEdit;
class QRadioButton;
class QSpinBox;

namespace wplus {

// The color picker of w+, like Photoshop's: a square field and a bar for the channel
// chosen with the radio buttons (H, S, B, R, G or B; the field shows the other two); a row per
// channel with a slider showing its gradient and a number; alpha the same way; hex; the new
// color next to the original one (a click goes back to it); the colors chosen last. Used by the
// theme editor, the text tools (and other plugins through PluginHost::pickColor /
// createColorButton) and anywhere else a color is chosen.
class WPLUS_EDITOR_EXPORT ColorPicker : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)

public:
    enum class Channel { Hue, Saturation, Brightness, Red, Green, Blue };

    explicit ColorPicker(QWidget *parent = nullptr);

    QColor color() const;
    void setColor(const QColor &color);
    void setOriginal(const QColor &color); // shown next to the new color; a click goes back to it
    Channel channel() const { return m_channel; }
    void setChannel(Channel channel);
    bool alphaShown() const { return m_alphaShown; }
    void setAlphaShown(bool shown);
    void setRecent(const std::vector<QColor> &colors);
    // The colors of the document, most used first, with their counts (a row "In the document";
    // hidden when empty). Equal colors count together whatever their notation (#f00, rgb(), hsl()).
    using CountedColors = std::vector<std::pair<QColor, int>>;
    void setDocumentColors(const CountedColors &colors);

    static QString channelKey(Channel channel); // "h", "s", "v", "r", "g", "b" (settings)
    static Channel channelFromKey(const QString &key);

    struct Hsv
    {
        double h = 0; // 0..360
        double s = 0; // 0..1
        double v = 0; // 0..1
    };
    // The channels 0..5 (Channel) and 6 (alpha) as 0..1, for the field, the bar and the sliders.
    static constexpr int kAlpha = 6;
    double channelValue(int channel) const;
    void setChannelValue(int channel, double value);
    QColor colorWith(int channel, double value) const; // the color with one channel changed

signals:
    void colorChanged(const QColor &color);
    void accepted(); // a double click on a recent color

private:
    friend class ColorField;
    void setHsv(const Hsv &hsv, double alpha);
    void setRgb(int r, int g, int b, double alpha);
    void updateFields();

    Hsv m_hsv;
    QColor m_exact; // set from RGB (hex, numbers, setColor): exactly that, not rounded through HSB
    double m_alpha = 1;
    QColor m_original;
    Channel m_channel = Channel::Hue;
    bool m_alphaShown = true;
    bool m_updating = false;
    class ColorField *m_field;
    class ChannelSlider *m_bar;          // the vertical bar next to the field
    class ChannelSlider *m_sliders[7];   // a row per channel and alpha
    QSpinBox *m_spins[7];
    QRadioButton *m_radios[6];
    QWidget *m_alphaWidgets[3];          // label, slider, number of the alpha row
    class ColorSwatch *m_new;
    class ColorSwatch *m_old;
    class SwatchRow *m_recent;
    class SwatchRow *m_documentColors;
    QWidget *m_documentLabel;
    QLineEdit *m_hex;
};

// The picker in a dialog with OK and Cancel.
class WPLUS_EDITOR_EXPORT ColorDialog : public QDialog
{
    Q_OBJECT

public:
    // What the picker starts with, and where its choices go (the window stores them in its
    // settings; the editor library reads no settings itself).
    struct Defaults
    {
        ColorPicker::Channel channel = ColorPicker::Channel::Hue;
        bool alpha = true;               // the alpha bar (when the caller allows alpha)
        std::vector<QColor> recent;      // the colors chosen last, newest first
    };
    static Defaults defaults();
    static void setDefaults(const Defaults &defaults);
    static void setDefaultsChanged(std::function<void(const Defaults &)> handler);

    ColorDialog(const QColor &initial, bool allowAlpha, QWidget *parent = nullptr);
    ColorPicker *picker() const { return m_picker; }
    // nullopt if cancelled. `documentColors`: the palette of the document the color is for.
    static std::optional<QColor> getColor(const QColor &initial, QWidget *parent, const QString &title = {}, bool allowAlpha = true,
                                          const ColorPicker::CountedColors &documentColors = {});

protected:
    void done(int result) override;

private:
    ColorPicker *m_picker;
    bool m_allowAlpha;
};

// A button with a swatch and the color's name; a click opens the ColorDialog.
class WPLUS_EDITOR_EXPORT ColorButton : public QToolButton
{
    Q_OBJECT
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)

public:
    explicit ColorButton(const QColor &color = Qt::white, bool allowAlpha = true, QWidget *parent = nullptr);
    QColor color() const { return m_color; }
    void setColor(const QColor &color);
    static QString colorName(const QColor &color); // #RRGGBB or #AARRGGBB (as Qt writes it)

signals:
    void colorChanged(const QColor &color);

private:
    QColor m_color;
    bool m_allowAlpha;
};

} // namespace wplus
