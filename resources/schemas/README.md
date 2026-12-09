# JSON Schemas that come with w+

w+ checks JSON and YAML files against a JSON Schema and completes keys and values from it
. These widely used schemas come with w+ so that this works without Internet access
(offline mode). The build copies this folder next to the program (`<program>/schemas`); after
installation on Linux it is `share/wplus/schemas`.

`catalog.json` says which files get which schema (`fileMatch`, as in the SchemaStore catalog)
and which local file stands for which URL (`files`). Online, w+ also uses the full SchemaStore
catalog and downloads further schemas when a document needs them; they are kept in
`<data>/schemas/cache`. Own schemas can be put into `<data>/schemas` and assigned in
Preferences > Formatting > Schemas.

Entries can also match by content: `rootKey` (JSON/YAML whose top-level object has
this key, FHIR's `resourceType`) and, for XSDs, `namespace` (the root element's namespace).

The files are the unmodified schemas of these sources, under their own licenses:

| File | Source | License |
|---|---|---|
| composer.json | https://getcomposer.org/schema.json (Composer, (C) Nils Adermann, Jordi Boggiano) | MIT, `LICENSE-Composer-MIT.txt` |
| gitlab-ci.json | https://gitlab.com/gitlab-org/gitlab-foss (app/assets/javascripts/editor/schema/ci.json, (C) GitLab Inc.) | MIT, `LICENSE-GitLab-MIT.txt` |
| compose-spec.json | https://github.com/compose-spec/compose-go (schema/compose-spec.json) | Apache-2.0, `LICENSE-Apache-2.0.txt` |
| fhir/fhir-r4.schema.json | https://hl7.org/fhir/R4/fhir.schema.json.zip (HL7 FHIR R4 4.0.1) | CC0, `LICENSE-FHIR.txt` |
| all others | https://www.schemastore.org (https://github.com/SchemaStore/schemastore) | Apache-2.0, `LICENSE-Apache-2.0.txt` |

Downloaded on 2026-11-17. To update them, download the URLs in `catalog.json` again.

## XML Schemas (XSD)

XML files are checked and completed from an XSD. The `xsd` entries of `catalog.json`
pick it by file name; `anyNamespace` compares local names only, `lenientAttributes` accepts
unknown attributes (MSBuild metadata).

| Folder/file | Source | License |
|---|---|---|
| xsd/maven-4.0.0.xsd | https://maven.apache.org/xsd/maven-4.0.0.xsd | Apache-2.0, `LICENSE-Apache-2.0.txt` |
| xsd/msbuild/ | https://github.com/dotnet/msbuild (src/MSBuild/Microsoft.Build*.xsd), (C) .NET Foundation and Contributors | MIT, `LICENSE-MSBuild-MIT.txt` |
| xsd/nuspec.xsd | https://github.com/NuGet/NuGet.Client (nuspec.xsd), (C) .NET Foundation | Apache-2.0, `LICENSE-NuGet-Apache-2.0-notice.txt` |
| xsd/fhir/ | https://hl7.org/fhir/R4/fhir-all-xsd.zip (fhir-single.xsd, fhir-xhtml.xsd, xml.xsd) | HL7 BSD-style notice in each file, `LICENSE-FHIR.txt` |
| xsd/xhtml/ | https://www.w3.org/2002/08/xhtml/ (xhtml1-strict, xhtml1-transitional) and https://www.w3.org/2001/xml.xsd, (C) W3C (MIT, INRIA, Keio) | W3C Software and Document License, `LICENSE-W3C.txt` |

Change: in `xsd/msbuild/MSBuild/Microsoft.Build.Core.xsd` a Target or Import is optional (SDK-style
projects import through the `Sdk` attribute); the line is marked with "w+".
