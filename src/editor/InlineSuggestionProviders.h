#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <vector>

namespace wplus {

// The plugins that suggest text for the grey inline preview, e.g. an
// AI plugin. Editors ask them when the format's own rules have no suggestion (also in plain
// text). And the filters that change or drop any suggestion before it is shown.
class WPLUS_EDITOR_EXPORT InlineSuggestionProviders : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // `source`: the plugin's id, handed to the filters with its suggestions.
    void add(InlineSuggestionProvider *provider, const QString &source = {});
    void remove(InlineSuggestionProvider *provider);
    const std::vector<InlineSuggestionProvider *> &providers() const { return m_providers; }
    QString sourceOf(const InlineSuggestionProvider *provider) const;

    void addFilter(InlineSuggestionFilter *filter);
    void removeFilter(InlineSuggestionFilter *filter);
    const std::vector<InlineSuggestionFilter *> &filters() const { return m_filters; }

private:
    std::vector<InlineSuggestionProvider *> m_providers;
    std::vector<QString> m_sources; // per provider
    std::vector<InlineSuggestionFilter *> m_filters;
};

} // namespace wplus
