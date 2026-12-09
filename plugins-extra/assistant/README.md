# Assistant plugin for w+

Chat with an AI model about the document, in a side panel. Not part of w+: a project
of its own, built against `wplus/PluginApi.h` (1.45 or later) only. No third-party code; Qt
Network speaks to the providers.

## Providers

- **Claude** (Anthropic Messages API, streamed; adaptive thinking, the effort switch, server-side
  refusal fallbacks for the models that have them, the system prompt cached)
- **ChatGPT** (OpenAI Chat Completions)
- **Gemini** (Google Generative Language API)
- **Claude Code** (the installed `claude` program with the user's Claude subscription, no API
  key): a worker `claude -p --input-format stream-json --output-format stream-json` in the
  document's folder, started when the panel opens and kept for the next questions (one JSON line
  each on standard input); started again with `--resume` when the model, effort or folder change,
  after Stop, and after 10 minutes without questions. It reads CLAUDE.md itself. Only the reading
  tools (Read, Glob, Grep), no MCP tools at all (`--strict-mcp-config`, `--disallowedTools
  "mcp__*"`, `ENABLE_CLAUDEAI_MCP_SERVERS=false` against the claude.ai connectors), nothing that
  would ask for permission (`--permission-prompts none`). Its tool calls and how much
  of the subscription's limit is used are shown in the chat. Switched on when `claude` is found.
- **Ollama** (local, no key)
- **OpenAI-compatible servers** of your own: LM Studio, llama.cpp's server, vLLM, OpenRouter, a
  company proxy ("Add Server..." in the preferences)

API keys are kept in w+'s secret store (the system keychain or the encrypted vault, the same as
the API menu's secrets) through `PluginHost::secret`, never in a file. In w+'s offline mode only
providers on this computer or in the local network are used.

## Use

- Toolbar button or Plugins > Assistant > Show Assistant opens the panel on the right.
- The model: the list at the top of the panel or the button in the status bar (all models of the
  checked providers). "Fetch Models" in the preferences reads a provider's list.
- Sent with a question: nothing, the selection (default), or the whole document (up to 400 KB).
- The project's instruction files are sent along: `CLAUDE.md`, `CLAUDE.local.md`,
  `.claude/CLAUDE.md`, `AGENTS.md`, `GEMINI.md` in the document's folder and every folder above
  it (the outermost first), and the user's own `~/.claude/CLAUDE.md`. The label under the chat
  shows which; they stay the same during a chat.
- A revised version of the text (the answer's largest code block holds most of the selection's or
  the document's lines, e.g. "comment the variables") opens as a comparison right away: your
  document on the left, the proposal on the right; take differences over one by one (Parallel
  menu, Ctrl+Left), Take All, or Discard (`PluginHost::proposeChange`, API 1.43). "Show as
  Comparison" does it by hand; Preferences can switch the automatic one off.
- "Insert Answer" puts the answer's first code block (or the whole answer) at the cursor.
- Enter sends, Shift+Enter starts a new line, Escape stops an answer.

## Build

```
cmake --preset windows
cmake --build --preset windows-release
ctest --test-dir ../../build/assistant-windows -C Release
```

Install: copy `build/assistant-windows/bin/Release/wplus_assistant.dll` into
`<w+ data>/plugins/assistant/` (Windows: `%APPDATA%/wplus/wplus/plugins/assistant/`).

Translations: `translations/org.wplus.assistant_de.ts` (German) and `_en.ts`
(only the English plural forms of `%n` texts) are built into the plugin. After changing UI texts:
`cmake --build --preset windows --target update_translations`, then
`python -I tools/translations_de.py` (it lists texts it has no German for; `tst_assistant` fails
while one is untranslated). Texts for the model (tool descriptions, results, the system prompt)
stay English.

## Tools (Claude API and Claude Code)

The model reads and changes documents through w+'s tools (`Tools.h`): `list_documents`,
`read_document` (open documents as the editor has them, with unsaved changes; with an open
proposal its working copy; other files from disk; parts with offset/limit), `search_documents`,
`edit_document` (old_string exactly once) and `write_document` (also a new file in an existing
folder: a new tab for its path, created on disk only when you take it over and save); `document_outline` (keys,
sections, headings, functions with their lines) and `query_document` (JSONPath/XPath) for open
documents; read-only git: `git_status`, `git_diff`, `git_log`, `git_show`, `git_blame` (the
installed git; never its pager, external diff programs or filters; nothing that changes the
repository). Changes are never applied: each
becomes a proposal in a comparison (also for other files the change needs, opened for it); the
proposal side is a working copy you may edit; follow-up questions build on it. Before each
question the model is told what you did with its proposals (edited, taken over, discarded, parts).
The Claude API calls them as tools; Claude Code reaches them through a small MCP server of the
plugin (127.0.0.1 only, a random token per session). ChatGPT and OpenAI-compatible servers get
them as functions, Gemini as function declarations, Ollama as tools. A local model that cannot use
tools (Ollama: "does not support tools") is asked again without them, and from then on for that
model. The chat is kept in one form (Claude's content blocks), so the model may change in the
middle of a chat, tool rounds included.

## The API menu and your own tools

`list_api_requests` shows the model the requests of w+'s API menu (as defined: `{parameters}`
and `{{variables}}` not filled in, never a secret value) and the active environment;
`send_api_request` sends one through the menu, with its authentication, certificates and the
environment's variables, and gives back status, headers and body (secret values as their
`{{placeholder}}`; the call appears in API > History). You are asked first: GET and HEAD once
per chat, every other method every time. A declined request is not sent.

Your own tools are JSON files in the plugin's data folder, `tools/*.json` (Preferences >
Plugins > Assistant > Your tools > Open Folder); they are read when a chat starts. A file holds
one tool, an array, or `{"tools": [...]}`:

```json
[
  {"name": "get_ticket", "description": "Reads a Jira ticket with its comments",
   "parameters": {"id": {"type": "string", "description": "The key, e.g. ABC-12"}},
   "required": ["id"],
   "request": {"method": "GET", "url": "{{jiraUrl}}/rest/api/2/issue/{id}",
               "headers": {"Authorization": "Bearer {{jiraToken}}", "Accept": "application/json"}}},
  {"name": "list_users", "description": "The users of the test system", "api": "Users / List users"},
  {"name": "sort_keys", "description": "Sorts the keys of the document in front", "command": "sortKeys"}
]
```

- `request`: method (GET, POST, PUT, PATCH, DELETE, HEAD), url, headers (an object or
  `"Name: value"` lines), body (text or JSON), contentType. `{name}` takes the model's argument
  (in the URL percent-encoded, in a JSON body JSON-escaped; arguments without a placeholder become
  query items); `{{variables}}` come from the API menu's active environment and its secret store.
- `api`: a request of the API menu by its id or path; the arguments are its parameters.
- `command`: a w+ command id (the command palette's commands); it runs on the document in front.
- `parameters`: JSON Schema properties (type `string` when none is given); `required`.
- `confirm`: `true` asks every time, `false` never; without it requests follow the rule above
  and commands are always asked.

There is no script engine: a tool is a request or a command, nothing else. Tools in a project's
folder are deliberately not read (a cloned repository could bring its own).

## Secrets

With "Replace passwords, keys and tokens by placeholders before sending" (Preferences > Plugins >
Assistant, on by default) the plugin replaces secrets by placeholders like `«SECRET_1»` in
everything it sends: the question, the selection or document sent along, CLAUDE.md, the tools'
results. The answer, "Insert Answer", the comparisons and the tools' input get the real values
back, so a proposal contains the real password again. The values are kept in memory only, for one
chat (`SecretMask`). Found are values of keys named like password, secret, token, api_key,
client_secret, credentials (`key=value`, `key: value`, JSON, PHP arrays, XML elements,
connection strings), common token formats (Anthropic, OpenAI, GitHub, GitLab, AWS, Slack, Google,
JWT), Bearer/Basic credentials, passwords in URLs, private keys, the API key in use, and your own
regular expressions. It is a guess: references (`${VAR}`, `%env(X)%`, `$password`), calls and
member access are left alone, and a secret without a telling name or format is not found.
Claude Code then gets no Read/Glob/Grep of its own (`--tools ""`): it reads files only through
w+'s tools. It still reads CLAUDE.md itself, unmasked.
