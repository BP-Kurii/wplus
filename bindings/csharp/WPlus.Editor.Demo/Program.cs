// A minimal WinForms editor built from the WPlusEditor control.

using WPlus.Editor;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm());
    }
}

internal sealed class MainForm : Form
{
    private readonly WPlusEditor _editor = new() { Dock = DockStyle.Fill, WordWrap = WordWrapMode.WindowWidth };
    private readonly ToolStripStatusLabel _status = new() { Spring = true, TextAlign = ContentAlignment.MiddleLeft };
    private readonly ToolStripStatusLabel _encoding = new();

    public MainForm()
    {
        Text = "w+ editor control (C#)";
        Size = new Size(1000, 700);

        var menu = new MenuStrip();
        var file = new ToolStripMenuItem("&Datei");
        file.DropDownItems.Add(new ToolStripMenuItem("Ö&ffnen...", null, (_, _) => OpenFile(), Keys.Control | Keys.O));
        file.DropDownItems.Add(new ToolStripMenuItem("&Speichern", null, (_, _) => SaveFile(false), Keys.Control | Keys.S));
        file.DropDownItems.Add("Speichern &unter...", null, (_, _) => SaveFile(true));
        file.DropDownItems.Add(new ToolStripSeparator());
        file.DropDownItems.Add("&Beenden", null, (_, _) => Close());
        var view = new ToolStripMenuItem("&Ansicht");
        var lineNumbers = new ToolStripMenuItem("&Zeilennummern") { CheckOnClick = true, Checked = true };
        lineNumbers.CheckedChanged += (_, _) => _editor.ShowLineNumbers = lineNumbers.Checked;
        var minimap = new ToolStripMenuItem("&Minimap") { CheckOnClick = true, Checked = true };
        minimap.CheckedChanged += (_, _) => _editor.ShowMinimap = minimap.Checked;
        var whitespace = new ToolStripMenuItem("&Leerzeichen anzeigen") { CheckOnClick = true };
        whitespace.CheckedChanged += (_, _) => _editor.ShowWhitespace = whitespace.Checked;
        view.DropDownItems.AddRange([lineNumbers, minimap, whitespace]);
        menu.Items.AddRange([file, view]);

        var status = new StatusStrip();
        status.Items.AddRange([_status, _encoding]);

        Controls.Add(_editor);
        Controls.Add(menu);
        Controls.Add(status);
        MainMenuStrip = menu;

        _editor.ModifiedChanged += (_, _) => UpdateStatus();
        _editor.HandleCreated += (_, _) => UpdateStatus();
    }

    private void UpdateStatus()
    {
        _status.Text = (_editor.FilePath ?? "Unbenannt") + (_editor.Modified ? " *" : string.Empty);
        _encoding.Text = _editor.EncodingName;
    }

    private void OpenFile()
    {
        using var dialog = new OpenFileDialog();
        if (dialog.ShowDialog(this) != DialogResult.OK)
            return;
        try
        {
            _editor.LoadFile(dialog.FileName);
        }
        catch (WPlusException error)
        {
            MessageBox.Show(this, error.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
        UpdateStatus();
    }

    private void SaveFile(bool askForName)
    {
        try
        {
            if (askForName || _editor.FilePath is null)
            {
                using var dialog = new SaveFileDialog();
                if (dialog.ShowDialog(this) != DialogResult.OK)
                    return;
                _editor.SaveAs(dialog.FileName);
            }
            else
            {
                _editor.Save();
            }
        }
        catch (WPlusException error)
        {
            MessageBox.Show(this, error.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
        UpdateStatus();
    }
}
