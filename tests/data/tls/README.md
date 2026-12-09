# TLS test certificates (tst_apitls)

Self-signed certificates and keys **for tests only**. They protect
nothing; never use them elsewhere. Created 2026-11-12 with OpenSSL 3.5:

- `server.crt`/`server.key`, `server2.crt`/`server2.key`: CN=localhost, SAN localhost and
  127.0.0.1, valid for 100 years; two of them to test a changed certificate.
- `client.crt`/`client.key`: a client certificate (CN=wplus test client);
  `client.p12` (PKCS#12, password `test-pass`) and `client-encrypted.key` (the key
  encrypted with AES-256, password `test-pass`).

Recreate with:

    openssl req -x509 -newkey rsa:2048 -nodes -keyout server.key -out server.crt -days 36500 \
        -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
    openssl req -x509 -newkey rsa:2048 -nodes -keyout client.key -out client.crt -days 36500 \
        -subj "/CN=wplus test client"
    openssl pkcs12 -export -in client.crt -inkey client.key -out client.p12 -passout pass:test-pass \
        -certpbe AES-256-CBC -keypbe AES-256-CBC -macalg sha256
    openssl pkey -in client.key -out client-encrypted.key -aes256 -passout pass:test-pass
