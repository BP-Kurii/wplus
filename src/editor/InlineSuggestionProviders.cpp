#include "InlineSuggestionProviders.h"

#include <algorithm>

namespace wplus {

void InlineSuggestionProviders::add(InlineSuggestionProvider *provider, const QString &source)
{
    if (provider && std::find(m_providers.begin(), m_providers.end(), provider) == m_providers.end()) {
        m_providers.push_back(provider);
        m_sources.push_back(source);
    }
}

void InlineSuggestionProviders::remove(InlineSuggestionProvider *provider)
{
    const auto it = std::find(m_providers.begin(), m_providers.end(), provider);
    if (it == m_providers.end())
        return;
    m_sources.erase(m_sources.begin() + (it - m_providers.begin()));
    m_providers.erase(it);
}

QString InlineSuggestionProviders::sourceOf(const InlineSuggestionProvider *provider) const
{
    const auto it = std::find(m_providers.begin(), m_providers.end(), provider);
    return it == m_providers.end() ? QString() : m_sources[size_t(it - m_providers.begin())];
}

void InlineSuggestionProviders::addFilter(InlineSuggestionFilter *filter)
{
    if (filter && std::find(m_filters.begin(), m_filters.end(), filter) == m_filters.end())
        m_filters.push_back(filter);
}

void InlineSuggestionProviders::removeFilter(InlineSuggestionFilter *filter)
{
    std::erase(m_filters, filter);
}

} // namespace wplus
