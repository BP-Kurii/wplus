[w+ manual](README.md) › Settings, themes and plugins

# Settings, themes and plugins

## Preferences

**View › Preferences** holds every setting, by page: general, new documents, session, toolbar, keyboard shortcuts, appearance and themes, formatting (editor behavior, document types, schemas, log files), the text, hex and graphic views, search, spelling, print, API, network and the plugins' own pages.

- **Settings per document type**: wrapping, indentation, minimap, invisible characters ... can differ for Markdown, JSON, logs and so on (Preferences › Formatting › Document Types). `.editorconfig` files are respected.
- **Keyboard shortcuts**: every menu command has an id and can get its own keys (**View › Keyboard Shortcuts**); the command palette (`Ctrl+Shift+P`) finds every command by name.
- **Profiles** (Preferences › Profiles) save the settings under a name and load them again; restore points undo a change of settings.
- **Language**: Preferences › General › Language; w+ ships English, German, Spanish, French, Italian, Polish, Russian, Japanese, Chinese (Simplified and Traditional), Danish and Dutch. Your own translations (`wplus_<code>.ts` or `.qm`) go into the `translations` folder of w+'s data folder; the shipped `.ts` files in the program's `translations` folder are a starting point.
- **Offline mode** (Preferences › Network): w+ then never goes to the Internet by itself (no dictionary or schema downloads); what it is for is on [Online and offline](online-and-offline.md).

## Themes

Light, dark and the system's colors are built in. Your own themes are JSON files in the `themes` folder of w+'s data folder and can change every color of the editor and the hex view, by key.

## Session

w+ restores the open tabs at the next start, with unsaved changes (they are backed up a few seconds after each change), bookmarks, highlights and the cursor positions. Restored tabs load only when you show them, so the window is there at once even with many tabs.

## Portable mode

A folder named `data` next to the program makes w+ portable: settings, themes, macros, notes and everything else are then kept there instead of in the user's profile.

## Plugins

What the included plugins do and how to use them is on [Included plugins and tools](plugins.md).

Formats, programming languages, binary formats and tools are plugins against a small, header-only API ([`src/pluginapi/wplus/PluginApi.h`](https://github.com/BP-Kurii/wplus/blob/main/src/pluginapi/wplus/PluginApi.h)). **Plugins › Plugin Manager** switches them on and off. **Install from File...** copies a plugin library (.dll on Windows, .so on Linux) into a folder of its own in your user data folder and starts it at once; when other libraries lie next to it (the plugin's own, such as whisper.dll of speech input), w+ offers to copy them too. **Remove <name>** is there for the plugins you installed yourself: it stops the plugin and deletes its folder (on Windows at the next start, while the library is still loaded). A plugin runs with your rights, so install only plugins from people you trust. A plugin built with a newer Qt than your w+ is refused by Qt; plugin authors build with Qt 6.8, the oldest Qt w+ supports.

Without writing C++:

- Programming languages are described in JSON ([the format](https://github.com/BP-Kurii/wplus/blob/main/src/plugins/languages/descriptions/README.md)); your own descriptions go into the folder that **Plugins › Programming Languages › Open the Folder of Language Descriptions** opens.
- Binary formats are described in JSON as well ([the format](https://github.com/BP-Kurii/wplus/blob/main/src/plugins/binary/formats/README.md)).

Optional plugins with their own projects are in `plugins-extra/`: an [AI assistant](https://github.com/BP-Kurii/wplus/blob/main/plugins-extra/assistant/README.md) panel (Claude, ChatGPT, Gemini, Ollama, Claude Code) and [speech input](https://github.com/BP-Kurii/wplus/blob/main/plugins-extra/speech/README.md) with whisper.cpp.
