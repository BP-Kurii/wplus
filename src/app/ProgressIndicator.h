#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QString>
#include <QWidget>

class QTimer;

namespace wplus {

// A compact, custom-drawn progress indicator for the status bar:
// an optional label, a slim rounded bar with a color gradient, and an optional
// value ("42 %" or "3 / 10"). Busy mode shows a gliding band; errors turn it red.
class ProgressIndicator : public QWidget
{
    Q_OBJECT

public:
    enum class Format { None, Percent, Count };

    explicit ProgressIndicator(QWidget *parent = nullptr);

    void setText(const QString &text);
    QString text() const { return m_text; }
    // total <= 0: busy (no known end) - a moving band instead of a fill.
    void setRange(qint64 total);
    void setValue(qint64 value);
    qint64 value() const { return m_value; }
    qint64 total() const { return m_total; }
    bool isBusy() const { return m_total <= 0; }
    void setFormat(Format format);
    // Turns the bar red and shows `message` as its tooltip.
    void setFailed(const QString &message);
    bool isFailed() const { return m_failed; }

    // The text and the value, e.g. "Indexing huge.log  42 %" (for tests and tooltips).
    QString label() const;
    QString valueText() const; // "42 %", "3 / 10", or empty
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void updateAnimation();

    static constexpr int kBarWidth = 140;

    QString m_text;
    qint64 m_total = 100;
    qint64 m_value = 0;
    Format m_format = Format::Percent;
    bool m_failed = false;
    QTimer *m_animation;
    QElapsedTimer m_clock; // drives the busy band
};

} // namespace wplus
