[w+ manual](README.md) › Command line

# Command line

`wplus` controls the running w+ from a terminal, a script or an AI tool. A command goes to the open window, waits for the answer, prints it and ends; if no w+ runs, one is started.

```
wplus manual/examples/team.json:29      # open a file at a line
wplus doc list                          # the open documents
wplus doc outline --doc team.json       # the structure tree as text
wplus doc query '$.members[?(@.active == false)].name'
wplus issues syntax                     # syntax errors of the active document
wplus search files TODO --folder src --filter '*.cpp'
wplus compare open old.yaml new.yaml
wplus edit replace 'new line' --lines 3
wplus re strings --doc program.exe      # reverse engineering: strings, entropy, disassembly
```

`wplus help` lists every command, `wplus help <command>` explains one, `--json` returns JSON. On Windows the command line is `wplus.com` (typed as `wplus` in a console). The full reference is [CLI.md](https://github.com/BP-Kurii/wplus/blob/main/CLI.md).

## For AI tools

`wplus mcp` is an MCP server over standard input and output: tools such as Claude Code can read the documents you have open (with unsaved changes), their outline, errors and search results, point at places in the window, propose changes as a comparison you accept or discard, and take screenshots.

## Safety

- Only programs of your own user account reach w+, through a local socket; there is no network port.
- Passwords, keys and tokens in text that leaves w+ are replaced by placeholders; a screenshot is refused while one is on screen.
- Every change is one undo step; commands that could lose data ask in the window first.
- Preferences › General › Command line switches remote control off; then `wplus` only opens files.
