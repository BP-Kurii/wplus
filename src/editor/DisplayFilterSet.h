#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <vector>

namespace wplus {

// All display filters of the application (registered by plugins). Editors,
// the search result list and the find dialog consult it, so hidden text is
// hidden everywhere it would be shown.
class WPLUS_EDITOR_EXPORT DisplayFilterSet : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    void add(DisplayFilter *filter);
    void remove(DisplayFilter *filter);
    bool isEmpty() const { return m_filters.empty(); }

    // While suspended, editors show the real text (e.g. while a key is held down).
    void setSuspended(bool suspended);
    bool isSuspended() const { return m_suspended; }
    // Filters apply to editors: not empty and not suspended.
    bool isActive() const { return !m_filters.empty() && !m_suspended; }

    // All ranges of all filters for one line, sorted by start. Overlaps are
    // resolved in favour of Blackout. Ignores the suspension.
    std::vector<FilterRange> ranges(QStringView line) const;
    // The line as it must appear in plain-text places like the result list:
    // censored characters become '*', blacked-out ones a full block.
    QString mask(const QString &line) const;
    // Does anything in `text` get hidden?
    bool hides(QStringView text) const { return !ranges(text).empty(); }

    // Tells listeners to redraw (filters changed their settings).
    void refresh() { emit changed(); }

signals:
    void changed();

private:
    std::vector<DisplayFilter *> m_filters;
    bool m_suspended = false;
};

} // namespace wplus
