#pragma once

#include "core/Entropy.h"
#include "editor/wplus_editor_export.h"

#include <QTimer>
#include <QWidget>

#include <memory>

namespace wplus {

class HexView;

// The entropy bar beside the hex view's scroll bar: the whole file from top to
// bottom, each part colored by its entropy (calm for padding and text, red for compressed or
// encrypted data), with the visible part framed. A click or drag scrolls the hex view there;
// the tooltip tells the value. Computed on a worker thread when made and a second
// after edits; reads at most 1024 × 64 KB even of a huge file (entropyProfile).
class WPLUS_EDITOR_EXPORT EntropyBar : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kBlocks = 1024;
    static constexpr int kDelayMs = 1000;

    explicit EntropyBar(HexView *hex);
    ~EntropyBar() override;

    const EntropyProfile &profile() const { return m_profile; }
    bool isComputing() const { return m_computing; }
    // The entropy of the block holding `offset`, or -1 while not computed.
    float entropyAt(qint64 offset) const;
    qint64 offsetAtY(int y) const;
    void recompute();
    // The bar's color for an entropy (bits per byte, 0 to 8).
    static QColor heatColor(float bits, const QColor &background);

    QSize sizeHint() const override;

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void cancel();

    HexView *m_hex;
    EntropyProfile m_profile;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    quint64 m_generation = 0;
    bool m_computing = false;
    bool m_stale = true; // not computed yet
    QTimer m_timer;
};

} // namespace wplus
