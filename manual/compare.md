[w+ manual](README.md) › Comparing files and folders

# Comparing files and folders

**File › Compare With** compares the current document with another open document or a file you choose. The two sides are shown next to each other, each with its own line numbers and minimap; lines that differ are colored and the changed words inside them highlighted. Filler rows keep equal lines side by side. While the content is identical, the cursor moves in both sides together.

![Two versions of a Docker Compose file compared](images/compare.png)

While a comparison is shown, the **Parallel** menu appears:

- **Next / Previous Difference** (`Alt+Down` / `Alt+Up`), first and last
- **Copy to Right / Left** (`Alt+Right` / `Alt+Left`) takes over the current difference; **Copy All** takes all of them. Both sides can be edited; the comparison follows.
- Ignore white space, case or line endings; **Compare Formatted** compares JSON/XML indented the same way; **Ignore the Order of Keys** of structured data.
- **Compare Bytes (Hex)** shows both files in hex views; **Find Inserted and Removed Bytes** aligns them even when bytes were inserted (for binary files this mode is on by itself).
- **Compare Again** (`F5`), **Swap Sides**.

Pictures can be compared as layers or side by side, with a difference image, when the graphic view is available.

## Folders

**File › Compare Folders** compares two folders: which files are equal, different, or only on one side, with filters by status. A double click opens the comparison of a file. Selected files and folders can be copied to the other side; a question first says how many files that would replace. Nothing is ever deleted.

## Git

In a Git repository, **Git › Compare with Last Commit** compares the document with its committed version, and the change bar beside the line numbers marks lines added, changed or deleted since then. **Git › File History** and **Blame** show who changed which line.
