/*
 * wplus_embed: the w+ editor widget behind a plain C interface.
 *
 * For hosts that are not C++/Qt, e.g. a C# WinForms UserControl through
 * P/Invoke. All functions must be called on the host's UI thread. Strings are
 * UTF-8 and zero-terminated. Functions that can fail return 0 on success and
 * a negative value on failure; wplus_last_error() then describes the problem.
 *
 * The editor is a native child window of the host window. Qt processes its
 * events through the host's message loop (no separate event loop is needed).
 */
#ifndef WPLUS_EMBED_H
#define WPLUS_EMBED_H

#include <stdint.h>

#ifdef _WIN32
#  ifdef WPLUS_EMBED_BUILD
#    define WPLUS_EMBED_API __declspec(dllexport)
#  else
#    define WPLUS_EMBED_API __declspec(dllimport)
#  endif
#else
#  define WPLUS_EMBED_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WPlusEditor WPlusEditor;

/* Events reported to the callback. */
enum WPlusEditorEvent {
    WPLUS_EVENT_CONTENTS_CHANGED = 1,
    WPLUS_EVENT_MODIFIED_CHANGED = 2,
    WPLUS_EVENT_CARET_MOVED = 3
};
typedef void (*WPlusEditorCallback)(WPlusEditor *editor, int event, void *userData);

/* Options for wplus_editor_set_option / wplus_editor_get_option. */
#define WPLUS_OPTION_LINE_NUMBERS "lineNumbers"   /* 0/1 */
#define WPLUS_OPTION_MINIMAP "minimap"             /* 0/1 */
#define WPLUS_OPTION_WORD_WRAP "wordWrap"          /* 0 off, 1 window width, 2 page width */
#define WPLUS_OPTION_WHITESPACE "whitespace"       /* 0/1: show spaces and tabs */
#define WPLUS_OPTION_LINE_ENDINGS "lineEndings"    /* 0/1 */
#define WPLUS_OPTION_PAGE_GUIDE "pageGuide"        /* 0/1 */
#define WPLUS_OPTION_ZOOM "zoom"                   /* percent, 40..400 */

/* Creates the Qt application object if the host has none. Call once before creating editors. */
WPLUS_EMBED_API int wplus_initialize(void);
/* The library version, e.g. "0.1.0". */
WPLUS_EMBED_API const char *wplus_version(void);
/* The last error of this thread, or "" (valid until the next call). */
WPLUS_EMBED_API const char *wplus_last_error(void);

/* Creates an editor inside `parentWindow` (an HWND on Windows, a window id elsewhere),
   or as a top-level window if it is NULL. Returns NULL on failure. */
WPLUS_EMBED_API WPlusEditor *wplus_editor_create(void *parentWindow);
WPLUS_EMBED_API void wplus_editor_destroy(WPlusEditor *editor);

/* Position and size inside the parent, in physical pixels. */
WPLUS_EMBED_API void wplus_editor_set_geometry(WPlusEditor *editor, int x, int y, int width, int height);
WPLUS_EMBED_API void wplus_editor_set_visible(WPlusEditor *editor, int visible);
WPLUS_EMBED_API void wplus_editor_focus(WPlusEditor *editor);

WPLUS_EMBED_API int wplus_editor_load(WPlusEditor *editor, const char *path);
WPLUS_EMBED_API int wplus_editor_save(WPlusEditor *editor);
WPLUS_EMBED_API int wplus_editor_save_as(WPlusEditor *editor, const char *path);

/* Replaces the whole text (one undo step); the text is encoded in the document's encoding. */
WPLUS_EMBED_API int wplus_editor_set_text(WPlusEditor *editor, const char *utf8);
/* Copies the text as UTF-8 into `buffer` (zero-terminated if it fits) and returns its length
   in bytes without the terminator. Call with buffer = NULL to get the length first. */
WPLUS_EMBED_API int64_t wplus_editor_get_text(WPlusEditor *editor, char *buffer, int64_t capacity);
/* The encoding name of the document, e.g. "UTF-8" or "Windows-1252". */
WPLUS_EMBED_API const char *wplus_editor_encoding(WPlusEditor *editor);

WPLUS_EMBED_API int wplus_editor_is_modified(WPlusEditor *editor);
WPLUS_EMBED_API int wplus_editor_undo(WPlusEditor *editor);
WPLUS_EMBED_API int wplus_editor_redo(WPlusEditor *editor);

WPLUS_EMBED_API int wplus_editor_set_option(WPlusEditor *editor, const char *name, int value);
WPLUS_EMBED_API int wplus_editor_get_option(WPlusEditor *editor, const char *name);

/* One callback per editor; NULL removes it. */
WPLUS_EMBED_API void wplus_editor_set_callback(WPlusEditor *editor, WPlusEditorCallback callback, void *userData);

#ifdef __cplusplus
}
#endif

#endif /* WPLUS_EMBED_H */
