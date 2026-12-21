# Security Policy

## Status & scope

`duckdb-salesforce` is at **v0.23.1 (own-repo) — read-only, feature-complete
for local use.** It is published in `duckdb/community-extensions` (added via
[#2037](https://github.com/duckdb/community-extensions/pull/2037)); the
community catalog currently serves **v0.23.1**, updated via
[#3836](https://github.com/duckdb/community-extensions/pull/3836) (full update
lineage in `README.md`; see `docs/community/description.yml` and the
"Community publication gate" section below). Live validation is **manual-only** and must be run only against an org
the maintainer is **authorized to use**; automated CI must never contact
Salesforce or require secrets. Treat it as pre-1.0 until a versioned release
explicitly states production readiness.

This policy is the enforced, reviewable form of the security gate in
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) Appendix C.4. It is a **hard
merge blocker**: no functional authentication or transport code (issues #3,
#4, and later) merges to `main` unless it satisfies every rule below.

## Secret handling (hard rules)

The sensitive items are `client_secret` (optional for public connected apps),
`refresh_token`, the JWT private key (`auth_source 'jwt'`), the `SF_*`
environment variables that carry them, the SFDX auth URL (`SF_SFDX_AUTH_URL`,
which embeds a refresh token), and the derived `access_token`.

1. **Never logged or echoed.** Secrets must not appear in log output, error
   messages, exception text, query plans, `EXPLAIN`, telemetry, or test
   fixtures. Error messages report only the *presence/absence* of an option
   (its key), never its value. (Implemented for parsing in
   `src/salesforce_config.cpp`.)
2. **Log masking.** When HTTP tracing/debug output is added (#4),
   `Authorization: Bearer …` headers and any token-bearing request/response
   fields must be redacted before they reach any sink.
3. **In-memory only.** Tokens are held in process memory for the lifetime of
   the ATTACH and never written to disk. No on-disk token cache, no plaintext
   in the catalog or metadata cache, until a separate, reviewed secure-storage
   design exists.
4. **Refresh-token / JWT only.** Only the OAuth 2.0 refresh-token flow and the
   JWT bearer flow (`auth_source 'jwt'`, RS256, unencrypted PEM key) are
   permitted. The JWT private key, the assembled JWT, and the signed assertion
   are held in memory only and never logged, echoed in errors, or persisted.
   The username-password OAuth flow and any handling of a Salesforce account
   password are **forbidden**.
5. **TLS always on.** All Salesforce traffic uses HTTPS with certificate
   verification enabled. No `verify=false` / insecure-TLS escape hatch ships
   in any build. On macOS, OpenSSL (via vcpkg) verifies against the system
   bundle at `/etc/ssl/cert.pem` with no setup; it does not read the Keychain,
   so a Keychain-only root (e.g. a corporate proxy) needs a bundle passed via
   `SSL_CERT_FILE` (see docs/INSTALL.md). This selects *which* trust anchors to
   verify against — it is **not** a bypass; verification remains on regardless.
6. **One local process and no shell.** The only process the extension starts is
   the Salesforce CLI, for `auth_source 'sf_cli'`, once per `ATTACH`
   (`src/salesforce_process.cpp`). It runs with a fixed argument list and no
   shell. The org name is checked against a strict allowlist. stdin and
   stderr are `/dev/null`. It is refused when `enable_external_access` is
   false. The CLI's output carries the auth URL, so it is read into memory
   only and never included in errors; failures report only the exit code and
   the CLI's JSON error name/message.

## Credential hygiene for users

- Use a dedicated **Connected App** scoped to the minimum required OAuth
  scopes; prefer a sandbox.
- Pass `client_secret` / `refresh_token` via `ATTACH` options from a secrets
  manager or environment indirection — avoid committing them to SQL scripts,
  notebooks, or version control.
- On a workstation where the Salesforce CLI is already logged in, prefer
  `auth_source 'sf_cli'`: the refresh token stays out of SQL text and
  environment variables, and the extension holds it in memory only.
- Rotate / revoke the refresh token if it may have been exposed.

## Community publication gate

Per `docs/ARCHITECTURE.md` Appendix C.5, **no** push, PR, tag, or release to
`duckdb/community-extensions` happens without explicit human go/no-go, after
multi-test evidence. This gate has applied to every community publication to
date (from [#2037](https://github.com/duckdb/community-extensions/pull/2037)
through the current
[#3836](https://github.com/duckdb/community-extensions/pull/3836); full lineage
in `README.md`) and continues to apply to any future community update — the community catalog
version is bumped only as its own explicit, separate step, never
automatically alongside an own-repo release. The default flow stays in
`flozer/duckdb-salesforce`.

## Reporting a vulnerability

This is an early-stage personal project. Report suspected security issues
privately to the repository owner via a **GitHub private security advisory**
(Security → Advisories) rather than a public issue. Please do not include live
credentials in a report.
