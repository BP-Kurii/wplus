# Structured formats

JSON, YAML, XML/HTML, INI, TOML and CSV files share one set of tools. Each format plugin builds a
structure tree of the document on a worker thread; colors, folding, the outline, the path in the
status bar, completion, checks and queries all read that one tree, so they always agree.
`.conf` files are recognized by their content (JSON-, INI- or XML-like).

![A JSON file with the outline and the path of the cursor in the status bar](images/json.png)

## Reading

- **Colors** per kind of token: keys, strings, numbers, booleans, INI sections, XML tags and
  attributes (themes can change every color).
- **The enclosing block** is tinted and its brackets or tags are highlighted.
- **The path at the cursor** is shown in the status bar: `$.members[2].email` for JSON and YAML,
  an XPath for XML, the section for INI.
- **View › Tool Windows › Outline** lists the tree; a click goes there, the filter finds keys.
- **Folding** by the structure: `Ctrl+Alt+F` folds the current level, `Alt+0` everything.
- **View › Word Wrap › Format Automatically** shows minified JSON or XML indented without
  changing the file.

## Writing

- **Completion** offers the keys that siblings of the same shape have; keys used often rank first,
  and an object does not need every key.
- After a comma inside a recognized structure, w+ offers a new entry of the same shape.
- **Auto-Sign** (toolbar) closes quotes, brackets and tags and adds commas while you type; switch
  it off for plain typing. The single behaviors are in Preferences › Formatting › Editor
  Behavior.
- **Edit › Apply Formatting** indents JSON/XML, **Edit › Remove White Space** writes it on one
  line; only white space changes.
- **Edit › Sort Keys A-Z / Z-A** for JSON, YAML and INI.
- **Language › Convert To** turns the data into another format (JSON, YAML, XML, TOML, INI ...)
  and tells you what could not be carried over.

## Checks and schemas

Syntax errors are marked where they are, also missing characters, and listed in **View › Tool
Windows › Syntax Errors**. Duplicate keys are reported.

JSON and YAML files are checked against a **JSON Schema**, XML against an **XSD**: from `$schema`,
from the file's name or content through the included catalog, or assigned in Preferences ›
Formatting › Schemas. The schema also feeds completion (keys and allowed values) and tooltips.
Schemas from the Internet are downloaded only when w+ is not in offline mode.

## Queries

**Search › Find** has a "Structure path" mode: JSONPath (`$.members[?(@.active == false)].name`)
or XPath (`//member[@role='lead']`) select every match in the document.

## CSV

CSV and TSV files show aligned columns. The Format toolbar sorts the file by a column and
switches **Table View**, a table with sorting and filtering (only of the view) where a double click
edits a cell.
