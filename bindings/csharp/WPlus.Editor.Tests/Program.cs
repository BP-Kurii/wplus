// Tests for the WPlusEditor UserControl. Exit code 0 = all checks passed.
// The form is never shown: the native editor lives in a hidden window.

using System.Text;
using WPlus.Editor;

internal static class Program
{
    private static int s_failures;

    private static void Check(bool condition, string what)
    {
        Console.WriteLine($"{(condition ? "PASS" : "FAIL")}: {what}");
        if (!condition)
            s_failures++;
    }

    [STAThread]
    private static int Main()
    {
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        // An exception inside a window message must fail the test, never open the
        // WinForms error dialog on the desktop of whoever runs the tests.
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.ThrowException);
        var directory = Directory.CreateTempSubdirectory("wplus-csharp-");
        try
        {
            using var form = new Form { ShowInTaskbar = false, Size = new Size(800, 600) };
            var editor = new WPlusEditor { Dock = DockStyle.Fill, ShowLineNumbers = false }; // set before creation
            form.Controls.Add(editor);
            _ = form.Handle;
            _ = editor.Handle; // creates the native editor without showing anything

            Check(editor.IsEditorCreated, "native editor created inside the control");
            // The version comes from CMake (project VERSION), never written here.
            var expected = Environment.GetEnvironmentVariable("WPLUS_EXPECTED_VERSION");
            Check(string.IsNullOrEmpty(expected) ? !string.IsNullOrEmpty(WPlusEditor.NativeVersion) : WPlusEditor.NativeVersion == expected,
                  $"native version ({WPlusEditor.NativeVersion}, expected {expected ?? "any"})");
            Check(!editor.ShowLineNumbers, "option set before creation is applied");

            int contentChanges = 0, modifiedChanges = 0;
            editor.ContentChanged += (_, _) => contentChanges++;
            editor.ModifiedChanged += (_, _) => modifiedChanges++;

            editor.Content = "Grüße\nWelt";
            Check(editor.Content == "Grüße\nWelt", "Content round trip with umlauts");
            Check(editor.Modified, "Modified after changing the text");
            Check(contentChanges > 0 && modifiedChanges == 1, $"events ({contentChanges} content, {modifiedChanges} modified)");
            Check(editor.Undo() && editor.Content == string.Empty, "Undo");
            Check(editor.Redo() && editor.Content == "Grüße\nWelt", "Redo");

            string latin = Path.Combine(directory.FullName, "latin.txt");
            File.WriteAllBytes(latin, Encoding.GetEncoding(1252).GetBytes("Grüße"));
            editor.LoadFile(latin);
            Check(editor.EncodingName == "Windows-1252", $"encoding detected ({editor.EncodingName})");
            Check(editor.Content == "Grüße", "file content as a .NET string");
            Check(!editor.Modified, "not modified after loading");

            editor.Content = "Ärger";
            string copy = Path.Combine(directory.FullName, "copy.txt");
            editor.SaveAs(copy);
            Check(File.ReadAllBytes(copy).SequenceEqual(Encoding.GetEncoding(1252).GetBytes("Ärger")), "saved in the file's encoding");
            Check(editor.FilePath == copy && !editor.Modified, "FilePath and Modified after SaveAs");

            editor.ShowMinimap = false;
            editor.WordWrap = WordWrapMode.PageWidth;
            editor.ZoomPercent = 150;
            Check(!editor.ShowMinimap && editor.WordWrap == WordWrapMode.PageWidth && editor.ZoomPercent == 150, "options");

            try
            {
                editor.LoadFile(Path.Combine(directory.FullName, "missing.txt"));
                Check(false, "loading a missing file throws");
            }
            catch (WPlusException error)
            {
                Check(error.Message.Length > 0, $"loading a missing file throws ({error.Message})");
            }

            editor.Size = new Size(300, 200); // resizing reaches the native window without errors
            Application.DoEvents();

            form.Controls.Remove(editor);
            editor.Dispose();
            Check(!editor.IsEditorCreated, "native editor destroyed with the control");
        }
        catch (Exception error)
        {
            Console.WriteLine($"FAIL: unexpected exception: {error}");
            s_failures++;
        }
        finally
        {
            directory.Delete(true);
        }
        Console.WriteLine(s_failures == 0 ? "All checks passed." : $"{s_failures} check(s) failed.");
        return s_failures == 0 ? 0 : 1;
    }
}
