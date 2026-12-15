[w+ manual](README.md) › [Areas of use](use-cases.md) › Configuration and data

# Configuration and data

Configuration files and data exports are where small mistakes cost the most: a missing comma, a wrong indentation, a key in the wrong place. w+ understands JSON, YAML, XML, HTML, INI, TOML and CSV and helps to get them right.

## Reading a file you do not know

1. Open it. Minified JSON or XML is shown indented (**View › Formatted View**, `Ctrl+Shift+M`; the file is not changed).
2. **View › Tool Windows › Outline** shows the tree; the filter finds keys.
3. The status bar shows the path of the cursor (`$.services.web.ports[0]`); a click copies it.
4. `Alt+0` folds everything, then unfold what you need.

## Changing it safely

- **Completion** offers the keys that siblings of the same shape have, and the keys and values a schema allows.
- **Schemas**: JSON and YAML files are checked against a JSON Schema (GitHub workflows, GitLab CI, Docker Compose, `package.json`, `tsconfig.json`, `appsettings.json`, Maven `pom.xml` ... are recognized by name; the common schemas come with w+), XML against an XSD. Errors are underlined where they are.
- **Edit › Sort Keys** sorts objects; **Apply Formatting** indents, **Remove White Space** writes one line.
- **Edit › Read-Only** protects a file you only want to look at.

## Finding values

**Search › Find** in the mode "Structure path" finds by place instead of by text: `$.users[?(@.active == false)].email`, `//dependency[scope='test']/artifactId`. All the rules and many examples are on [Queries: JSONPath and XPath](queries.md).

## Converting

**Language › Convert To** turns a document into JSON, YAML, XML, TOML, INI or CSV in a new tab, and says what could not be carried over (comments, for example). CSV files become JSON arrays of objects, using the header row as keys.

## Comparing versions

**File › Compare With** shows two versions side by side. **Parallel › Compare Formatted** compares JSON or XML indented the same way, **Ignore the Order of Keys** ignores sorted keys, so only real changes remain ([Comparing files](compare.md)).

## Tables (CSV)

CSV and TSV files show their columns aligned and colored. The Format toolbar sorts the file by a column and switches the **Table View**, a real table with sorting, filtering and editing; see [CSV](structured-formats.md#csv).
