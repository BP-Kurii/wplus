# Translations of w+

These are the translations that come with w+, as Qt `.ts` files (XML). They are a starting point
for your own:

1. Copy a file into your own translation folder (Preferences > General > Language > Open Folder;
   `<data>/translations`), e.g. as `wplus_nl.ts` for Dutch. The part after `wplus_` is the
   language code (`nl`, `pt_BR`, ...).
2. Write the translations into the `<translation>` elements, with any text editor (w+ too) or with
   Qt Linguist. Remove `type="unfinished"` from an entry when it is done: unfinished entries show
   the English text.
3. Restart w+ and choose the language in Preferences > General > Language.

A `.ts` file is read as it is; a `.qm` file made by Qt's `lrelease` works too. A file of your own
with the code of a language that comes with w+ (e.g. `wplus_de.ts`) replaces that translation,
for corrections.

Texts with `%n` have plural forms (`<numerusform>`): one for Japanese or Chinese, two for most
languages ("1 file", "2 files"), three for Polish or Russian. `%1`, `%2` are values filled in by
w+ and must stay; `&` marks the letter of a keyboard shortcut (Alt+letter) in menus and buttons.

Plugins: `<plugin id>_<code>.ts` (e.g. `org.wplus.assistant_nl.ts`) in the same folder translates
a plugin that brings its own texts.
