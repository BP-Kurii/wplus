using System.Runtime.InteropServices;

namespace WPlus.Editor;

/// <summary>P/Invoke declarations for wplus_embed (src/embed/wplus/wplus_embed.h).</summary>
internal static class NativeMethods
{
    private const string Library = "wplus_embed";

    internal const int EventContentsChanged = 1;
    internal const int EventModifiedChanged = 2;
    internal const int EventCaretMoved = 3;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void EditorCallback(IntPtr editor, int editorEvent, IntPtr userData);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_initialize();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern IntPtr wplus_version();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern IntPtr wplus_last_error();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern IntPtr wplus_editor_create(IntPtr parentWindow);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void wplus_editor_destroy(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void wplus_editor_set_geometry(IntPtr editor, int x, int y, int width, int height);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void wplus_editor_set_visible(IntPtr editor, int visible);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void wplus_editor_focus(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_load(IntPtr editor, [MarshalAs(UnmanagedType.LPUTF8Str)] string path);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_save(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_save_as(IntPtr editor, [MarshalAs(UnmanagedType.LPUTF8Str)] string path);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_set_text(IntPtr editor, [MarshalAs(UnmanagedType.LPUTF8Str)] string text);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern long wplus_editor_get_text(IntPtr editor, byte[]? buffer, long capacity);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern IntPtr wplus_editor_encoding(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_is_modified(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_undo(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_redo(IntPtr editor);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_set_option(IntPtr editor, [MarshalAs(UnmanagedType.LPUTF8Str)] string name, int value);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int wplus_editor_get_option(IntPtr editor, [MarshalAs(UnmanagedType.LPUTF8Str)] string name);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void wplus_editor_set_callback(IntPtr editor, EditorCallback? callback, IntPtr userData);

    internal static string Utf8(IntPtr text) => Marshal.PtrToStringUTF8(text) ?? string.Empty;
}
