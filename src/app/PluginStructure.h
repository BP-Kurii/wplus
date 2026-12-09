#pragma once

#include <wplus/PluginApi.h>

#include <functional>

class QObject;

namespace wplus {

class EditorView;

// PluginHost::documentOutline / queryDocument (1.45) for one view: waits until its
// structure matches the text, then builds the outline (as View > Outline does) or runs the
// JSONPath/XPath query (as the Find dialog's structure mode does) on a worker thread. `done` is
// called once on the GUI thread; an error after 20 s without a tree (the tab was closed, the
// analysis hangs). Nothing is called once `owner` is destroyed. An empty `query`: the outline.
void answerStructure(QObject *owner, EditorView *view, const QString &query, int maxEntries,
                     std::function<void(const StructureAnswer &)> done);

} // namespace wplus
