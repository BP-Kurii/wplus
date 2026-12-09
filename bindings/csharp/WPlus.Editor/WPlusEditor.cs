using System.ComponentModel;
using System.Text;

namespace WPlus.Editor;

/// <summary>How long lines are wrapped.</summary>
public enum WordWrapMode
{
    /// <summary>No wrapping; long lines scroll horizontally.</summary>
    Off = 0,
    /// <summary>Wrap at the width of the control.</summary>
    WindowWidth = 1,
    /// <summary>Wrap at the page width guide.</summary>
    PageWidth = 2,
}

/// <summary>An error reported by the native editor.</summary>
public class WPlusException : Exception
{
    /// <summary>Creates the exception with the native error message.</summary>
    public WPlusException(string message) : base(message) { }
}

/// <summary>
/// The w+ text editor (a Qt widget) as a Windows Forms control: line numbers,
/// change bar, minimap, word wrap, encodings, files of any size.
/// </summary>
/// <remarks>
/// The native editor is created together with the control's window handle and
/// destroyed with it. Properties set before that are applied when it is created.
/// </remarks>
[ToolboxItem(true)]
[DefaultEvent(nameof(ContentChanged))]
public class WPlusEditor : UserControl
{
    private IntPtr _editor;
    private readonly NativeMethods.EditorCallback _callback;
    private readonly Dictionary<string, int> _options = new()
    {
        ["lineNumbers"] = 1, ["minimap"] = 1, ["wordWrap"] = 0, ["whitespace"] = 0,
        ["lineEndings"] = 0, ["pageGuide"] = 1, ["zoom"] = 100,
    };

    /// <summary>The text changed (typing, undo, loading, ...).</summary>
    public event EventHandler? ContentChanged;
    /// <summary><see cref="Modified"/> changed.</summary>
    public event EventHandler? ModifiedChanged;
    /// <summary>The caret moved.</summary>
    public event EventHandler? CaretMoved;

    /// <summary>Creates the control.</summary>
    public WPlusEditor()
    {
        _callback = OnNativeEvent; // kept in a field so the GC does not collect it
        SetStyle(ControlStyles.Selectable, true);
        TabStop = true;
    }

    /// <summary>The version of the native library.</summary>
    public static string NativeVersion => NativeMethods.Utf8(NativeMethods.wplus_version());

    /// <summary>True once the native editor exists (after the handle was created).</summary>
    [Browsable(false)]
    public bool IsEditorCreated => _editor != IntPtr.Zero;

    /// <summary>The whole text. Setting it replaces the text as one undo step.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Content
    {
        get
        {
            var editor = RequireEditor();
            long length = NativeMethods.wplus_editor_get_text(editor, null, 0);
            if (length < 0)
                throw LastError();
            var buffer = new byte[length + 1];
            NativeMethods.wplus_editor_get_text(editor, buffer, buffer.Length);
            return Encoding.UTF8.GetString(buffer, 0, (int)length);
        }
        set => Check(NativeMethods.wplus_editor_set_text(RequireEditor(), value ?? string.Empty));
    }

    /// <summary>Unsaved changes exist.</summary>
    [Browsable(false)]
    public bool Modified => IsEditorCreated && NativeMethods.wplus_editor_is_modified(_editor) != 0;

    /// <summary>The encoding of the document, e.g. "UTF-8" or "Windows-1252".</summary>
    [Browsable(false)]
    public string EncodingName => IsEditorCreated ? NativeMethods.Utf8(NativeMethods.wplus_editor_encoding(_editor)) : "UTF-8";

    /// <summary>The file that was loaded or saved last, or null.</summary>
    [Browsable(false)]
    public string? FilePath { get; private set; }

    /// <summary>Show line numbers.</summary>
    [Category("Appearance"), DefaultValue(true)]
    public bool ShowLineNumbers { get => GetOption("lineNumbers") != 0; set => SetOption("lineNumbers", value ? 1 : 0); }

    /// <summary>Show the minimap instead of a vertical scroll bar.</summary>
    [Category("Appearance"), DefaultValue(true)]
    public bool ShowMinimap { get => GetOption("minimap") != 0; set => SetOption("minimap", value ? 1 : 0); }

    /// <summary>Show spaces and tabs.</summary>
    [Category("Appearance"), DefaultValue(false)]
    public bool ShowWhitespace { get => GetOption("whitespace") != 0; set => SetOption("whitespace", value ? 1 : 0); }

    /// <summary>Show line endings.</summary>
    [Category("Appearance"), DefaultValue(false)]
    public bool ShowLineEndings { get => GetOption("lineEndings") != 0; set => SetOption("lineEndings", value ? 1 : 0); }

    /// <summary>Show the page width guide.</summary>
    [Category("Appearance"), DefaultValue(true)]
    public bool ShowPageGuide { get => GetOption("pageGuide") != 0; set => SetOption("pageGuide", value ? 1 : 0); }

    /// <summary>How long lines are wrapped.</summary>
    [Category("Behavior"), DefaultValue(WordWrapMode.Off)]
    public WordWrapMode WordWrap { get => (WordWrapMode)GetOption("wordWrap"); set => SetOption("wordWrap", (int)value); }

    /// <summary>Zoom in percent (40 to 400).</summary>
    [Category("Appearance"), DefaultValue(100)]
    public int ZoomPercent { get => GetOption("zoom"); set => SetOption("zoom", Math.Clamp(value, 40, 400)); }

    /// <summary>Opens a file (the encoding is detected).</summary>
    public void LoadFile(string path)
    {
        Check(NativeMethods.wplus_editor_load(RequireEditor(), path));
        FilePath = path;
    }

    /// <summary>Saves to <see cref="FilePath"/>.</summary>
    public void Save() => Check(NativeMethods.wplus_editor_save(RequireEditor()));

    /// <summary>Saves to another file, which becomes <see cref="FilePath"/>.</summary>
    public void SaveAs(string path)
    {
        Check(NativeMethods.wplus_editor_save_as(RequireEditor(), path));
        FilePath = path;
    }

    /// <summary>Undoes the last change; false if there is none.</summary>
    public bool Undo() => IsEditorCreated && NativeMethods.wplus_editor_undo(_editor) == 0;

    /// <summary>Redoes the last undone change; false if there is none.</summary>
    public bool Redo() => IsEditorCreated && NativeMethods.wplus_editor_redo(_editor) == 0;

    /// <inheritdoc />
    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        if (LicenseManager.UsageMode == LicenseUsageMode.Designtime)
            return; // the designer shows an empty control
        if (NativeMethods.wplus_initialize() != 0)
            throw LastError();
        _editor = NativeMethods.wplus_editor_create(Handle);
        if (_editor == IntPtr.Zero)
            throw LastError();
        NativeMethods.wplus_editor_set_callback(_editor, _callback, IntPtr.Zero);
        foreach (var (name, value) in _options)
            NativeMethods.wplus_editor_set_option(_editor, name, value);
        UpdateGeometry();
    }

    /// <inheritdoc />
    protected override void OnHandleDestroyed(EventArgs e)
    {
        if (IsEditorCreated)
        {
            NativeMethods.wplus_editor_set_callback(_editor, null, IntPtr.Zero);
            NativeMethods.wplus_editor_destroy(_editor);
            _editor = IntPtr.Zero;
        }
        base.OnHandleDestroyed(e);
    }

    /// <inheritdoc />
    protected override void OnSizeChanged(EventArgs e)
    {
        base.OnSizeChanged(e);
        UpdateGeometry();
    }

    /// <inheritdoc />
    protected override void OnGotFocus(EventArgs e)
    {
        base.OnGotFocus(e);
        if (IsEditorCreated)
            NativeMethods.wplus_editor_focus(_editor);
    }

    private void UpdateGeometry()
    {
        if (IsEditorCreated)
            NativeMethods.wplus_editor_set_geometry(_editor, 0, 0, ClientSize.Width, ClientSize.Height);
    }

    private void OnNativeEvent(IntPtr editor, int editorEvent, IntPtr userData)
    {
        switch (editorEvent)
        {
            case NativeMethods.EventContentsChanged: ContentChanged?.Invoke(this, EventArgs.Empty); break;
            case NativeMethods.EventModifiedChanged: ModifiedChanged?.Invoke(this, EventArgs.Empty); break;
            case NativeMethods.EventCaretMoved: CaretMoved?.Invoke(this, EventArgs.Empty); break;
        }
    }

    private int GetOption(string name) =>
        IsEditorCreated ? NativeMethods.wplus_editor_get_option(_editor, name) : _options[name];

    private void SetOption(string name, int value)
    {
        _options[name] = value;
        if (IsEditorCreated)
            Check(NativeMethods.wplus_editor_set_option(_editor, name, value));
    }

    private IntPtr RequireEditor() =>
        IsEditorCreated ? _editor : throw new InvalidOperationException("The editor is created together with the control's handle.");

    private static void Check(int result)
    {
        if (result != 0)
            throw LastError();
    }

    private static WPlusException LastError() => new(NativeMethods.Utf8(NativeMethods.wplus_last_error()));
}
