"""Fills translations/wplus_<lang>.ts from tools/i18n/texts/<lang>.json.

German has its own script (translations_de.py); the other languages that come with w+ keep their
texts in JSON files, keyed by the English source text:

    {"texts": {"&File": "&Archivo", "%n file(s)": ["%n archivo", "%n archivos"]},
     "contexts": {"wplus::FolderPanel": {"&Open": "A&brir"}}}

"contexts" holds the few texts translated differently in one tr() context (mostly for unique
mnemonics in a menu). Plural texts (%n) list the language's forms: one for Japanese, two for
Spanish/French/Italian, three for Polish/Russian. Run after the update_translations target:

    python -I tools/i18n/fill_translations.py translations/wplus_es.ts translations/wplus_fr.ts ...

Prints the texts still missing; tst_translations fails while any is untranslated.
"""

import json
import os
import sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))


def fill(path):
    tree = ET.parse(path)
    language = tree.getroot().get("language")
    with open(os.path.join(HERE, "texts", f"{language}.json"), encoding="utf-8") as f:
        data = json.load(f)
    texts = data.get("texts", {})
    contexts = data.get("contexts", {})
    filled = 0
    missing = []
    for context in tree.getroot().findall("context"):
        name = context.find("name").text
        for message in context.findall("message"):
            source = message.find("source").text
            translation = message.find("translation")
            if translation.get("type") in ("vanished", "obsolete"):
                continue
            text = contexts.get(name, {}).get(source, texts.get(source))
            if text is None:
                if translation.get("type") == "unfinished" or not (translation.text or "").strip():
                    missing.append(f"{name}: {source!r}")
                continue
            if message.get("numerus") == "yes":
                forms = translation.findall("numerusform")
                values = text if isinstance(text, list) else [text]
                while len(forms) < len(values):
                    forms.append(ET.SubElement(translation, "numerusform"))
                for form, value in zip(forms, values + [values[-1]] * (len(forms) - len(values))):
                    form.text = value
            else:
                translation.text = text if isinstance(text, str) else text[0]
            translation.attrib.pop("type", None)
            filled += 1
    with open(path, "wb") as out:
        out.write(b'<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n')
        tree.write(out, encoding="utf-8", xml_declaration=False)
        out.write(b"\n")
    print(f"{path}: {filled} translations filled")
    if missing:
        print(f"missing ({len(missing)}):\n  " + "\n  ".join(missing[:50]))
    return not missing


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    results = [fill(path) for path in sys.argv[1:]]
    sys.exit(0 if all(results) else 1)
