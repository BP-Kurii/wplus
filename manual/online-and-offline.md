[w+ manual](README.md) › [Settings, themes and plugins](settings-and-plugins.md) › Online and offline

# Online and offline

w+ works completely without the Internet. A few comfort features can fetch something from it; the **network mode** decides whether w+ may do that by itself.

At the first start w+ asks whether the computer has Internet access. The answer can be changed at any time in **Preferences › Network**.

## What offline mode does

In offline mode w+ never connects to the Internet on its own:

- **Spelling dictionaries** are not downloaded. German and English come with w+; further dictionaries (Hunspell `.dic`/`.aff`) can be copied into the `dictionaries` folder of w+'s data folder by hand.
- **JSON Schemas** named in a file (`$schema`) or in the schema catalog are not downloaded; schemas that come with w+ or that you assign from a local file still work.
- **Search › Search on the Internet** is hidden.
- **File › Open Address** and `Ctrl+Shift+Click` on web links download nothing.
- Plugins are told that w+ is offline: the AI assistant, for example, then only uses models on this computer or in the local network (Ollama or another compatible server).

What still works:

- **API requests** go wherever you send them, in both modes: you start them yourself.
- **Files on FTP and SFTP servers** ([views](views.md)) open and save in both modes, for the same reason: mostly they are servers in your own network.
- `Ctrl+Click` on a link hands it to your browser; w+ itself downloads nothing.

## When to use which

- **Offline** for computers without Internet access (isolated networks, labs, forensic workstations), when files must not cause any network traffic, or when a company's rules forbid programs fetching things on their own.
- **Online** for convenience: dictionaries in further languages, schemas for many configuration files (`package.json`, GitHub workflows, Docker Compose ...) with completion and checks, and the Internet search.

Independent of the mode, w+ treats opened files as untrusted: a file can never make w+ run a program, reach another computer or download something without asking.

## Fixed by an administrator

A file `wplus-defaults.ini` next to the program (on Linux also `/etc/wplus/wplus-defaults.ini`) gives the mode for every user, so the first start does not ask:

```ini
[network]
offline=true
locked=true
```

Without `locked` it is only the default, and each user can still change it. With `locked=true` Preferences › Network shows the mode but cannot change it. `wplus --offline` starts w+ offline for that session only.
