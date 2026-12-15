[w+ manual](README.md) › API requests

# API requests

The **API** menu sends HTTP requests (REST) and shows the answers as documents, with the same colors, folding and outline as any JSON or XML file. **API › Manage APIs** organizes requests in groups; each top-level entry is one JSON file in w+'s data folder, so it can be shared or kept in Git.

## A request

- Method, URL, query, headers and a body: text, form, multipart or a file.
- **Send** (and **Send Again**) opens the answer as a document with parts for the body, headers and timing. Every call is kept in the history and can be compared with the current one.
- Values from an answer can be extracted into variables (JSONPath, XPath, headers), and a request can name another one to run first, for example a login.
- **Run All** on a group sends its requests one after another and lists the results.

## Environments and secrets

`{{variables}}` in URLs, headers and bodies come from the chosen environment (development, test, production ...). Secret values such as passwords and tokens are never written to a file: they are kept in the Windows Credential Manager, in an encrypted vault, or only for the session (Preferences › API).

Authentication: Basic, Bearer token, API key, and OAuth2 (with PKCE and a local loopback port), inherited from the group. Certificates are trusted on first use; client certificates and proxies are set per environment.

## Import

Postman collections and environments, OpenAPI 3 and Swagger 2 descriptions (JSON or YAML) become groups of requests. The routes of Symfony, Flask and FastAPI projects can be read from their source code (it is only read, never run).

API requests are not affected by w+'s offline mode: they go only where you send them.
