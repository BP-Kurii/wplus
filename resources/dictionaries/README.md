# Dictionaries that come with w+

These spelling dictionaries are shipped with w+ so that spell checking works without
downloading anything (offline mode). The build copies this folder next to the program
(`<program>/dictionaries`); after installation on Linux it is `share/wplus/dictionaries`. The
user's own folder `<data>/dictionaries` is searched first, so a downloaded dictionary of the same
language replaces the one shipped here. More languages can be copied into either folder
(`<language>/index.aff` and `index.dic`).

The files are separate data files that w+ reads at run time. They keep their own licenses, which
are not w+'s license.

## de: German (de_DE)

- Hunspell dictionary derived from igerman98, (C) 1999-2016 Björn Jacke.
- License: GNU General Public License version 2 or 3 (GPL-2.0 OR GPL-3.0); see `de/license`,
  `de/GPL-2.txt` and `de/GPL-3.txt`.
- Source: igerman98 by Björn Jacke, https://www.j3e.de/ispell/igerman98/ (the source from which
  the dictionary is generated). The files here are the unmodified `index.aff`/`index.dic` of the
  npm package `dictionary-de` 3.0.0 (https://github.com/wooorm/dictionaries/tree/main/dictionaries/de),
  the de_DE Hunspell dictionary in UTF-8.

## en: English (en_US)

- Hunspell dictionary from SCOWL (Spell Checker Oriented Word Lists), (C) Kevin Atkinson and
  others, http://wordlist.aspell.net/
- License: MIT- and BSD-style licenses (see `en/license`).
- The files here are the unmodified `index.aff`/`index.dic` of the npm package `dictionary-en`
  4.0.0 (https://github.com/wooorm/dictionaries/tree/main/dictionaries/en).
