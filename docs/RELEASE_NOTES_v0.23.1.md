# duckdb-salesforce v0.23.1

> **macOS live TLS validated and works with no setup.** Patch release. Supported
> DuckDB set unchanged: **{v1.5.6, v2.0.0, v2.0.1}**. No new function, setting,
> or write capability (28 functions, unchanged).
>
> **Includes v0.23.0.** v0.23.0 had a release commit (`41bf047`) but was never
> tagged or published. Everything in
> [RELEASE_NOTES_v0.23.0.md](RELEASE_NOTES_v0.23.0.md) ships with this release:
> the fixture-backed Report Bridge token map for Contact address/phone and
> User `CELL` columns, plus the gated live test fixes.

## What changed

- **macOS TLS guidance corrected**
  ([PR #100](https://github.com/flozer/duckdb-salesforce/pull/100)). Older docs
  said OpenSSL-via-vcpkg has no default CA bundle on macOS and that live use
  needs `SSL_CERT_FILE`. That is wrong: the vcpkg OpenSSL is built with
  `OPENSSLDIR=/etc/ssl`, and macOS ships the system CA bundle at
  `/etc/ssl/cert.pem`, so Salesforce's certificate verifies with no setup.
  - `INSTALL.md`, `SECURITY.md` and the EN/PT usage guides now say so. They
    keep `SSL_CERT_FILE` only for a root CA that exists solely in the macOS
    Keychain (typically a corporate TLS-inspecting proxy), with a recipe that
    combines `/etc/ssl/cert.pem` with the System keychain roots.
  - `INSTALL.md` lists the local macOS build dependencies (`cmake`, `ninja`,
    `pkgconf`, vcpkg).
  - `PRE_COMMUNITY_CHECKLIST.md` #5 and `ROADMAP.md` #9 record the gap as
    closed by evidence.
- **macOS TLS error hint fixed.** On a verification failure the macOS-only
  message no longer suggests `$(brew --prefix)/etc/openssl@3/cert.pem`, a path
  that exists only when Homebrew `openssl@3` is installed. It says the
  certificate was untrusted, expired or for the wrong host. For a
  Keychain-only root it says to append the root to a copy of
  `/etc/ssl/cert.pem`: `SSL_CERT_FILE` replaces the default anchors, so a
  bundle with only that root would break Salesforce. Linux and Windows
  messages are unchanged.

Certificate verification stays on in every build. No insecure-TLS path was
added.

## Live macOS evidence (maintainer, Apple M1, 2026-11-29)

These checks used dummy credentials only (no real credentials and no org
data). They ran against the community v0.22.1 binary and a local build of
this release on DuckDB v2.0.1:

| Check | Result |
|---|---|
| `login.salesforce.com`, no `SSL_CERT_FILE` | TLS verifies; Salesforce returns HTTP 400 `invalid_client_id` |
| `self-signed` / `expired` / `untrusted-root.badssl.com` | rejected with the macOS hint |
| `SSL_CERT_FILE=/nonexistent SSL_CERT_DIR=/nonexistent` → Salesforce | rejected (negative control) |

## Packaging notes

- Release assets are built against **DuckDB v1.5.6**, unchanged.
- DuckDB v2.0.0 / v2.0.1 users build from source against their ref, or install
  from the DuckDB community registry after the separate maintainer-approved
  descriptor update.
- Published v0.22.1 and earlier tags and releases remain untouched.

## Why v0.23.1 (patch)

Error-message text and documentation only. No behavior, API, or
supported-version change.

## Validation

**Local macOS arm64 Release build** (`make release` + `make test_release`,
DuckDB submodule v1.5.6 `069cc9f9`): offline suite passed, 60 test cases and
1710 assertions; 5 tests skipped (gated on `SF_LIVE_CLIENT_ID` /
`SF_SFDX_AUTH_URL`).

### Official CI run record

`MainDistributionPipeline.yml` run [46333306814](https://github.com/flozer/duckdb-salesforce/actions/runs/46333306814)
on `main` at `6147a85` completed successfully: **9/9 platform jobs passed** (3
DuckDB refs x 3 platforms). The 3 per-ref `Generate matrix` jobs also passed;
the 3 `matrix.duckdb_arch` jobs are expected template placeholders and are
skipped.

| Platform | DuckDB v1.5.6 | DuckDB v2.0.0 | DuckDB v2.0.1 |
|---|---:|---:|---:|
| `linux_amd64` | pass | pass | pass |
| `windows_amd64` | pass | pass | pass |
| `osx_arm64` | pass | pass | pass |

## Gates

- **Community update**: pending explicit C.5 GO. The live community descriptor
  continues to serve v0.22.1 until a separate maintainer-approved submission.
