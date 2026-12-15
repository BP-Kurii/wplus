[w+ manual](README.md) › [Structured formats](structured-formats.md) › Queries: JSONPath and XPath

# Queries: JSONPath and XPath

A **structure path** finds values by their place in the data instead of by their text: "the name of every inactive member", "the `id` of every `login` element with a refresh token". w+ understands a subset of **JSONPath** (for JSON, YAML, INI and TOML) and of **XPath** (for XML and HTML). A path that starts with `$` is JSONPath, one that starts with `/` is XPath.

## Where paths are used

- **Search › Find** (`Ctrl+F`), mode "Structure path (JSONPath, XPath)": **Find Next** (`F3`) selects one match after another, **Find All** lists every match in Search Results, **Count** counts them, **Bookmark All** sets a bookmark on each. Paths find, but do not replace.
- **The path in the status bar** is the path of the cursor (`$.members[2].email`, `/project/dependencies/dependency[3]/version`). A click copies it, a right click offers **Search with This Path**, a quick start for your own query.
- **Search › Find Values / Structure Path** runs a path over the parts of a binary file that the binary formats recognize (`//section[@name='.text']`, see [Hex view](hex-and-binary.md)).
- **API requests** extract values from answers into variables with the same paths ([API requests](api-requests.md)).
- On the command line: `wplus doc query '$.members[*].name'` ([Command line](command-line.md)).

The query runs on the structure tree that w+ builds anyway, on a worker thread, so it is fast even for files of several megabytes.

## JSONPath

The examples use this file:

```json
{
  "users": [
    {"name": "Anna", "age": 34, "admin": true,  "tags": ["a", "b"]},
    {"name": "Bert", "age": 27, "admin": false, "mail": null},
    {"name": "Cem",  "age": 51, "admin": false, "tags": ["c"]}
  ],
  "name": "top"
}
```

| Path | What it selects | Result |
|---|---|---|
| `$` | the whole document | |
| `$.users[0].name` | a key, then an index (from 0) | `"Anna"` |
| `$.users[-1].age` | a negative index counts from the end | `51` |
| `$['users'][1]['name']` | keys in brackets (for keys with spaces or dots) | `"Bert"` |
| `$.users[*].name` | every element of an array (`.*` for every key) | Anna, Bert, Cem |
| `$..name` | `..` searches at every depth | Anna, Bert, Cem, top |
| `$.users[0].tags[*]` | every element of a nested array | `"a"`, `"b"` |

### Filters

`[?( ... )]` keeps the elements for which the condition holds. `@` is the element itself.

| Path | Result |
|---|---|
| `$.users[?(@.age > 30)].name` | Anna, Cem |
| `$.users[?(@.age <= 27)].name` | Bert |
| `$.users[?(@.name == 'Cem')].age` | 51 |
| `$.users[?(@.name != "Cem")].age` | 34, 27 |
| `$.users[?(@.admin == true)].name` | Anna |
| `$.users[?(@.mail == null)].name` | Bert |
| `$.users[?(@.tags)].name` | Anna, Cem (the key exists) |
| `$.users[?(@.age > 30 && @.admin == false)].name` | Cem |
| `$..tags[?(@ == 'b')]` | `"b"` (compares the element itself) |
| `$..[?(@.age >= 51)].name` | Cem (filter at every depth) |

Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`. Values: `'text'` or `"text"`, numbers, `true`, `false`, `null`. Several conditions are joined with `&&`; a path after `@` can go deeper (`@.address.city == 'Bonn'`).

### YAML, INI and TOML

YAML is queried exactly like JSON. In INI files the sections are the keys of the top level: `$.server.port` is `port` in `[server]`, `$..port` finds it in every section, `$[?(@.port > 9000)].port` keeps sections by a value. Keys before the first section are at the top (`$.top`).

## XPath

The examples use this file:

```xml
<s:Envelope xmlns:s="urn:x"><s:Body>
  <login id="7"><token>abc</token><token kind="refresh">def</token></login>
  <login id="12"><token>ghi</token><empty/></login>
</s:Body></s:Envelope>
```

| Path | What it selects | Result |
|---|---|---|
| `/Envelope/Body/login/@id` | a path from the root; a last step `@name` selects an attribute | `id="7"`, `id="12"` |
| `//token/text()` | `//` finds elements at any depth; `text()` their text | abc, def, ghi |
| `//token[2]` | the second `token` of each parent (counted from 1) | `<token kind="refresh">def</token>` |
| `//token[last()]/text()` | the last of each parent | def, ghi |
| `//token[@kind]/text()` | elements that have an attribute | def |
| `//token[@kind='refresh']/text()` | an attribute with a value | def |
| `/s:Envelope/s:Body/login[@id > 10]/token/text()` | comparisons with numbers | ghi |
| `//login[token='def']/@id` | a child element with a value | `id="7"` |
| `//login[token/text()='ghi' and @id='12']/@id` | conditions joined with `and` | `id="12"` |
| `//*[@kind]/text()` | `*` is any element | def |

Rules:

- Namespace prefixes are ignored: `s:Envelope` and `Envelope` are the same step.
- Predicates: `[n]`, `[last()]`, `[@a]`, `[@a='v']`, `[b='v']`, `[b/c='v']`, `[text()='v']`, `[.='v']`, with `!=`, `<`, `<=`, `>`, `>=` too, joined with `and`.
- In HTML, element and attribute names ignore case: `//div[@class='note']` also finds `<DIV CLASS="note">`.
- `/login` finds nothing here: a path that starts with one `/` starts at the root element.

## What is not supported

Functions such as `contains()`, `count()` or `length()`, `or`, unions (`a | b`), slices (`[1:3]`) and scripts in filters are not part of the subset. When a path cannot be read, the find dialog names the place of the error.
