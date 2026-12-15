[w+ manual](README.md) › Structured formats

# Structured formats

JSON, YAML, XML/HTML, INI, TOML and CSV files share one set of tools. Each format plugin builds a structure tree of the document on a worker thread; colors, folding, the outline, the path in the status bar, completion, checks and queries all read that one tree, so they always agree. `.conf` files are recognized by their content (JSON-, INI- or XML-like).

![A JSON file with the outline and the path of the cursor in the status bar](images/json.png)

## Reading

- **Colors** per kind of token: keys, strings, numbers, booleans, INI sections, XML tags and attributes (themes can change every color).
- **The enclosing block** is tinted and its brackets or tags are highlighted.
- **The path at the cursor** is shown in the status bar: `$.members[2].email` for JSON and YAML, an XPath for XML, the section for INI.
- **View › Tool Windows › Outline** lists the tree; a click goes there, the filter finds keys.
- **Folding** by the structure: `Ctrl+Alt+F` folds the current level, `Alt+0` everything.
- **View › Formatted View** (`Ctrl+Shift+M`) shows minified JSON, XML, CSS or JavaScript indented without changing the file. A web page on one long line shows like a pretty-printed one: block elements on rows of their own, text and inline elements (`<b>`, `<a>`, `<img>`) flowing in their row, scripts and styles formatted by their language. Switched off, every file shows its raw text, exactly as it is in the file ([Views](views.md)).

## Writing

- **Completion** offers the keys that siblings of the same shape have; keys used often rank first, and an object does not need every key.
- After a comma inside a recognized structure, w+ offers a new entry of the same shape.
- **Auto-Sign** (toolbar) closes quotes, brackets and tags and adds commas while you type; switch it off for plain typing. The single behaviors are in Preferences › Formatting › Editor Behavior.
- **Edit › Apply Formatting** indents JSON/XML, **Edit › Remove White Space** writes it on one line; only white space changes.
- **Edit › Sort Keys A-Z / Z-A** for JSON, YAML and INI.
- **Language › Convert To** turns the data into another format (JSON, YAML, XML, TOML, INI ...) and tells you what could not be carried over.

## Checks and schemas

Syntax errors are marked where they are, also missing characters, and listed in **View › Tool Windows › Syntax Errors**. Duplicate keys are reported.

JSON and YAML files are checked against a **JSON Schema**, XML against an **XSD**: from `$schema`, from the file's name or content through the included catalog, or assigned in Preferences › Formatting › Schemas. The schema also feeds completion (keys and allowed values) and tooltips. Schemas from the Internet are downloaded only when w+ is not in offline mode.

## Queries

**Search › Find** has a "Structure path" mode: JSONPath (`$.members[?(@.active == false)].name`) or XPath (`//member[@role='lead']`) find values by their place in the data. Every rule, with many examples, is on [Queries: JSONPath and XPath](queries.md).

## CSV

CSV and TSV files (also with `;` or `|` between the fields) show their columns aligned, each in its own color; the first row is recognized as a header when it looks like one. Fields in quotes may contain separators and line breaks.

![A CSV file with its columns aligned, the table view below](images/csv.png)

The **Format** toolbar of a CSV file has:

- **Sort by Column A-Z / Z-A**: sorts the rows of the file by the column of the cursor; numbers and dates are sorted by value, the header row stays on top. One undo step.
- **Header Row**: whether the first row holds the column titles, when the automatic choice is wrong.
- **Table View**: the rows as a table below the text. A click on a column title sorts the table, the filter field keeps only rows containing a text; both change only the view, the file keeps its order. A double click edits a cell, and the change goes into the file. The row header shows the line in the file; **Show in Text** in the context menu goes there. Files up to 256 MB.

With **View › Formatted View** switched off, the file shows its raw lines. **Language › Convert To** turns a CSV file into JSON (an array of objects, the header row as keys), YAML or XML, and back.
