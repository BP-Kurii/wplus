#pragma once

#include "core/ByteDiff.h"

#include <QTimer>
#include <QWidget>

#include <memory>
#include <stop_token>

class QSplitter;

namespace wplus {

class Document;
class EditorView;
class HexView;

// The byte comparison of a compare tab: both documents in hex views side by side,
// differing bytes in color, a bar where one side has bytes the other lacks, an overview of all
// differences at the right. Aligned (inserted and removed bytes found) or at the same offsets.
// The views scroll together by the comparison; the caret is mirrored in equal bytes.
class ByteCompare : public QWidget
{
    Q_OBJECT

public:
    // `looks`: the compare tab's editors, whose settings, theme and zoom the hex views take.
    ByteCompare(Document *left, Document *right, const EditorView *looks[2], bool aligned, QWidget *parent = nullptr);
    ~ByteCompare() override;

    HexView *view(int side) const { return m_views[side]; }
    int activeSide() const { return m_active; }
    HexView *activeView() const { return m_views[m_active]; }

    bool isAligned() const { return m_aligned; }
    void setAligned(bool aligned);
    void recompare();
    bool isComparing() const { return m_running; }
    const ByteDiffResult *result() const { return m_result.get(); }
    QString summary() const;

    int currentDifference() const { return m_current; }
    bool gotoDifference(int direction);
    bool gotoFirstDifference();
    bool gotoLastDifference();
    // Copies the difference at the caret (or the current one), or all bytes, to the other side as
    // one undo step. False if nothing was copied.
    bool copyToOtherSide(bool toRight, bool all = false);

    static constexpr qint64 kMaxCopy = qint64(256) << 20; // bytes copied at most at once

signals:
    void compared();
    void activeSideChanged();
    void message(const QString &text);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void apply(std::shared_ptr<ByteDiffResult> result);
    void updateMarks();
    void syncScroll(int from);
    void mirrorCaret(int from);
    int blockAtCaret() const;
    void showDifference(int block);

    class Overview;
    Document *m_documents[2];
    HexView *m_views[2] = {nullptr, nullptr};
    Overview *m_overview = nullptr;
    QSplitter *m_splitter = nullptr;
    int m_active = 0;
    bool m_aligned = true;
    std::shared_ptr<ByteDiffResult> m_result;
    int m_current = -1;
    qint64 m_shownCaret[2] = {-1, -1};
    bool m_running = false;
    bool m_again = false;
    quint64 m_generation = 0;
    std::shared_ptr<std::stop_source> m_stop;
    bool m_syncing = false;
};

} // namespace wplus
