# w+ – Demo-Dateien für die Präsentation

Alle Dateien sind klein und so gebaut, dass jede Funktion sofort sichtbar wird. Der Test
`tst_demo` prüft, dass jede Datei das hier genannte Schema bekommt und genau die genannten
Fehler zeigt. Ändert man eine Datei, muss man dort die Zahl anpassen.

Tasten: **Strg+Leertaste** öffnet die Vorschlagsliste, **Tab** übernimmt den grauen Ghost-Text,
**Esc** verwirft ihn. Der Ghost-Text aus dem Schema erscheint, sobald der Cursor in einer leeren
Zeile steht (hinklicken, Pfeiltasten oder Enter) bzw. in XML nach `<element ` im Start-Tag. Er
schlägt das nächste fehlende **Pflichtfeld** vor. Tippt man einen Namen an, übernimmt die
Vorschlagsliste (dann kein grauer Text). Voraussetzung: *Ghost-Text* und *Auto-Sign* sind an. Fehler: rot unterwellt = Syntax, gelb = Verstoß gegen das Schema; die
Markierung steht auch im Änderungsbalken und in der Minimap. Die Liste aller Fehler:
*Ansicht > Syntaxfehler*. Der Pfad an der Cursorposition steht in der Statusleiste.

## 01-katalog – Schemas, die w+ mitbringt (nach dem Dateinamen)

| Datei | Schema |
|-------|--------|
| `package.json` | npm |
| `composer.json` | Composer |
| `tsconfig.json` | TypeScript |
| `docker-compose.yml` | Compose Specification |
| `.github/workflows/build.yml` | GitHub Actions |

Vorführen:
1. `package.json` öffnen, unter `"engines"` eine neue Zeile, `"` tippen: die Liste zeigt alle
   Schlüssel des Schemas mit Typ und Beschreibung (z. B. `"bugs"`, `"homepage"`, `"type"`).
2. `"type": ` und Strg+Leertaste: die erlaubten Werte `"commonjs"` (Standard) und `"module"`.
3. Maus über einen Schlüssel: Tooltip mit der Beschreibung aus dem Schema.
4. `mit-fehlern/package.json`: 4 Fehler – Version als Zahl, `"ja"` statt `true`, Skript als
   Liste, Abhängigkeit als Zahl.
5. `mit-fehlern/docker-compose.yml`: 2 Fehler – `privileged` als Liste, `depends_on` als Text.

## 02-eigene-schemas – eigene Schemas

Drei Wege, ein eigenes Schema zuzuordnen:

- **`$schema` in der Datei** (relativ zur Datei): `kunde-04711.json` → `kunde.schema.json`.
- **Kommentarzeile in YAML**: `# yaml-language-server: $schema=./app-config.schema.json`
  (dieselbe Zeile, die VS Code versteht).
- **Zuordnung in den Einstellungen**: *Einstellungen > Formatierung > Schemas*, Muster
  `bestellung-*.json` → Pfad zu `bestellung.schema.json` (absolut). Danach zeigt
  `bestellung-4711.json` 2 Fehler (Menge 0, Lieferart „Morgen“).

Vorführen:
1. **Ghost-Text, Pflichtfelder**: `kunde-neu.json` öffnen, Cursor ans Ende der `"$schema"`-Zeile,
   `,` und Enter: in der neuen Zeile erscheint grau `"kundennummer": ` (das erste fehlende
   Pflichtfeld). Tab, Wert eintippen, `,` Enter – der nächste Vorschlag ist `"name": `, dann
   `"email": `, `"status": `.
2. **Angefangener Schlüssel**: `"ra` tippen → die Liste zeigt `rabatt` mit Typ und Beschreibung.
3. **Werte**: bei `"status": ` Strg+Leertaste – `"aktiv"` (Standardwert, oben), `"gesperrt"`,
   `"archiviert"` mit der Beschreibung.
4. **Veraltet**: `fax` steht ganz unten in der Liste (im Schema `deprecated`).
5. `kunde-fehler.json`: 9 Fehler – Muster der Kundennummer, zu kurzer Name, unbekannter Status,
   Rabatt über 30, fehlender Ort, PLZ mit 4 Stellen, Land `FR`, doppeltes Schlagwort, unbekanntes
   Feld `notiz`.
6. YAML: `app-config-neu.yaml`, nach `port: 8080` Enter und die Einrückung löschen → Ghost-Text
   `datenbank: ` (Pflichtfeld). `app-config-fehler.yaml`: 5 Fehler (Port zu groß, `tls: ja`,
   `url` fehlt, `pool: 0`, Level `laut`).

## 03-xml – XML Schema (XSD)

| Datei | Schema |
|-------|--------|
| `pom.xml` | Maven POM 4.0 (mitgeliefert) |
| `Demo.App.csproj` | MSBuild (mitgeliefert) |
| `Demo.Paket.nuspec` | NuGet (mitgeliefert) |
| `seite.xhtml` | XHTML 1.0 (mitgeliefert) |
| `bibliothek.xml` | eigenes `bibliothek.xsd` über `xsi:noNamespaceSchemaLocation` |

Vorführen:
1. **Ghost-Text Element**: `bibliothek-neu.xml`, in die leere Zeile klicken: grau `<name></name>`
   (Pflicht-Element), Tab setzt den Cursor zwischen die Tags.
2. **Ghost-Text Attribut**: in einer neuen Zeile `<buch ` tippen → grau `id=""`, Tab setzt den
   Cursor in die Anführungszeichen; nach dem Wert hinter `"` ein Leerzeichen → `art=""`.
3. **Werte**: in `art="` Strg+Leertaste – `gedruckt`, `ebook`, `hörbuch`.
4. **Elemente**: in `<buch>` `<` tippen → Liste in der Reihenfolge des Schemas (`titel` zuerst,
   Pflicht-Elemente oben), mit Beschreibung aus `xs:documentation`.
5. `bibliothek-fehler.xml`: 7 Fehler – `version` fehlt, `art="cd"`, `sprache="en"` (fest `de`),
   ISBN-Muster, Preis `teuer`, `id` fehlt, `<titel>` fehlt.
6. `mit-fehlern/pom.xml`: `<versions>` statt `<version>` (1 Fehler, mit Liste der erlaubten
   Elemente). `mit-fehlern/seite.xhtml`: 4 Fehler (`<title>` fehlt, `align="mitte"`, `alt` fehlt,
   unbekanntes `<befund>`).
7. Wohlgeformtheit: in irgendeiner Datei ein schließendes Tag löschen → rot.

## 04-fhir – HL7 FHIR R4

w+ bringt das FHIR-R4-Schema (JSON) und die FHIR-XSDs mit. Erkannt wird FHIR **am Inhalt**,
nicht am Dateinamen: JSON mit `"resourceType"` oben, XML im Namensraum `http://hl7.org/fhir`.
(Zusätzlich gelten `*.fhir.json`, `*.fhir.yaml`, `*.fhir.xml`.) Geprüft wird die jeweilige
Ressource – über `resourceType` wird aus den 146 Ressourcen die richtige gewählt, auch in
Bundles für jeden Eintrag.

Vorführen:
1. `patient.json`, `beobachtung.json`, `bundle.json`: keine Fehler.
2. `neu.json` (eine leere Observation): in die leere Zeile klicken → grau `"code": `, das erste
   Pflichtfeld; nach Tab, Wert, `,` und Enter kommt `"status": `. Dann
   Strg+Leertaste bei `"status": ` → `registered`, `preliminary`, `final`, … mit Beschreibung.
   `"` in der nächsten Zeile → alle Felder einer Observation.
3. `patient-fehler.json`: 5 Fehler – `"active": "ja"`, `system: "handy"`, `gender: "weiblich"`,
   Geburtsdatum `17.05.1982` (FHIR will `1982-05-17`), unbekanntes Feld `geburtsort`.
4. `patient.xml` / `patient-fehler.xml` (4 Fehler): dasselbe als XML; in XML ist auch die
   Reihenfolge der Elemente festgelegt (`<name>` muss vor `<gender>` stehen).
5. Gliederung (*Ansicht > Gliederung*) und Strukturpfad-Suche (*Suchen > Suchen*, Modus
   „Strukturpfad“): z. B. `$.entry[*].resource.resourceType` in `bundle.json`.

## Weitere Dateien für die Vorführung

- **CSV**: `../samples/csv/customers.csv` (Spaltenansicht, Tabellenansicht, Sortieren),
  `export-de.csv` (Semikolon), `measurements.tsv`.
- **Logs**: `../samples/log/services.log` (mehrzeilige Einträge, Stacktraces),
  `app.log`, `nginx-access.log`, `php_error.log`, `python-app.log`: *Ansicht > Log-Filter*,
  Statistik, Verfolgen-Modus.
- **CSS**: `../samples/css/styles.css` (Farben neben den Zeilennummern, Farbwähler per Klick).
- **Markdown**: `../markdown-demo/demo.md` (gerendert; *Datei > Als HTML exportieren*).
