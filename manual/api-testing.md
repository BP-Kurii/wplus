[w+ manual](README.md) › [Areas of use](use-cases.md) › Testing web APIs

# Testing web APIs

The **API** menu is a small REST client inside the editor: the answers are documents with the same colors, folding, outline and queries as any JSON or XML file.

1. **API › Manage APIs**: create a group and a request (method, URL, headers, body), or import a Postman collection or an OpenAPI/Swagger description.
2. Put values that differ between servers into an **environment**: `{{baseUrl}}/users`, with `baseUrl` set for development, test and production. Passwords and tokens go into the secret store, never into a file.
3. **Send**: the answer opens as a document. Find values with a JSONPath query ([Queries](queries.md)), compare it with an earlier answer from the history.
4. **Extract** a value (a token from a login answer) into a variable, and let other requests run the login first.
5. **Run All** sends a whole group, one request after another, and lists the results: a quick smoke test.

API requests also work in offline mode: you start them yourself. See [API requests](api-requests.md).
