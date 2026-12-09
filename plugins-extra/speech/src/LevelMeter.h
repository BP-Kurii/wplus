#pragma once

#include <QWidget>

namespace speech {

// The microphone's level in the status bar: a bar from -60 dB to 0 dB that falls back slowly,
// green while the sound counts as speech, grey otherwise. Shows whether anything arrives.
class LevelMeter : public QWidget
{
    Q_OBJECT

public:
    explicit LevelMeter(QWidget *parent = nullptr);
    // `peak`: the loudest sample (0..1) since the last call.
    void setLevel(float peak, bool speech);
    void reset();
    // A short word left of the bar ("Dictation", "Recognizing..."); empty: none.
    void setText(const QString &text);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    float m_shown = 0.0f; // 0..1 of the bar
    float m_hold = 0.0f;  // the recent maximum
    int m_holdTicks = 0;
    bool m_speech = false;
    QString m_text;
};

} // namespace speech
