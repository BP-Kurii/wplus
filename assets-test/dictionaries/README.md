# Spelling dictionaries for development and tests

Hunspell dictionaries (`index.aff`, `index.dic`, `license`, `package.json`) downloaded on
2026-11-15 from https://github.com/wooorm/dictionaries (folder `dictionaries/<language>`),
which collects the LibreOffice/Hunspell dictionaries, all converted to UTF-8.

They are **not part of w+** and are not shipped with it: their licenses differ (see each
`license` file and `package.json`), e.g. German GPL-2.0/GPL-3.0, Czech GPL-2.0, Italian
GPL-3.0, English MIT+BSD, French MPL-2.0, Russian BSD-3-Clause. w+ downloads dictionaries
at run time, when the user asks for them in the preferences (spec: "Wörterbücher herunter
laden").

Languages: de, en (US), en-GB, fr, pl, ru, hu, it, cs, es, pt (Brazil), pt-PT. Chinese
(simplified and traditional) has no Hunspell dictionary: Chinese text is not spell checked.

To download them again:

```
for lang in de en en-GB fr pl ru hu it cs es pt pt-PT; do
  mkdir -p $lang
  for f in index.aff index.dic license package.json; do
    curl -sf -o "$lang/$f" "https://raw.githubusercontent.com/wooorm/dictionaries/main/dictionaries/$lang/$f"
  done
done
```

Tests that need them (`tst_spelling`) are skipped while they are missing.
