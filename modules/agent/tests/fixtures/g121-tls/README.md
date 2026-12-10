# G121 TLS test fixture

`server.crt` / `server.key` are a **test-only** self-signed certificate for
`localhost` / `127.0.0.1`, generated for `tests/g121_external_tls.py`.

They are not production credentials and must not be reused outside this test.
Regenerate with any self-signed certificate tool; the test verifies the chain
and hostname, so the certificate must keep a `localhost` SAN and be usable as a
trust anchor for the Python client.
