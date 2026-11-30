# Installing `duckdb-salesforce` (local build)

`duckdb-salesforce` is an out-of-tree DuckDB extension published in the DuckDB
Community Extensions registry. Install and load the signed build with:

```sql
INSTALL salesforce FROM community;
LOAD salesforce;
```

For development and local testing, build from source and load the **unsigned**
artifact as described below. Community updates remain human-gated; see
[PRE_COMMUNITY_CHECKLIST.md](PRE_COMMUNITY_CHECKLIST.md).

## Supported DuckDB versions

Extensions are **version-locked** to the DuckDB they were built against. This
extension is built + tested against **DuckDB v1.5.6, v2.0.0, and v2.0.1** (dual-line: one source tree, version selected at build time), per
the official `MainDistributionPipeline.yml` matrix (each passes on Linux
x64, Windows x64, and macOS arm64).

v1.5.4 and v1.5.5 support was **dropped 2026-11-12** (maintainer decision,
scope reduction) now that v2.0.0 is a shipped LTS line and production runs
v1.5.6. v1.5.2 and v1.5.3 were **dropped earlier, 2026-09-14** (also scope
reduction, not a code fix); they previously failed to compile on
Windows x64 (DuckDB's vendored `fmt` header against the current GitHub
Windows toolchain; root cause never isolated) while still passing on Linux
x64 and macOS arm64 — see README.md's "Dropped versions" section for the
historical evidence, not reproduced here. The pinned DuckDB +
`extension-ci-tools` commits live in the git submodules; use the matching
DuckDB build/CLI for the artifact you produce.

DuckDB v2.0.0 support shipped in `v0.20.0`; `v0.20.1` completes the
vector-cardinality and projected `STRUCT IS NULL` compatibility fix. The
v2.0.1 bugfix patch was added to the supported matrix in `v0.22.0`
(2026-11-23; no source change - the dual-line v2.x path already covered it). The
[original readiness investigation](superpowers/specs/2026-08-27-duckdb-v2-c-api-readiness.md)
is retained as historical design context.

## Prerequisites

Common: `git`, CMake ≥ 3.5, a C++17 compiler, OpenSSL.

- **Linux**: `gcc`/`g++`, `make`, `ninja-build`, `libssl-dev` (OpenSSL is also
  pulled via vcpkg by the standard build). First Linux build is validated by the
  Ubuntu CI job (see `.github/workflows/`).
- **Windows**: Visual Studio Build Tools (MSVC + CMake + Ninja) and vcpkg.
  OpenSSL is resolved via the vcpkg manifest (`vcpkg.json`), triplet
  `x64-windows-static` (must match DuckDB's `/MT` runtime).
- **macOS (Apple Silicon / `osx_arm64`)**: Xcode command-line tools, plus
  `brew install cmake ninja pkgconf` and a vcpkg checkout for OpenSSL
  (`VCPKG_TOOLCHAIN_PATH=<vcpkg>/scripts/buildsystems/vcpkg.cmake GEN=ninja
  make release`). The `osx_arm64` build + offline tests are validated by CI.
  **Live TLS works with no setup**: the vcpkg OpenSSL is built with
  `OPENSSLDIR=/etc/ssl`, and macOS ships the system CA bundle at
  `/etc/ssl/cert.pem`, so Salesforce's certificate verifies out of the box
  (maintainer-verified 2026-11-29 on the community build and a local build;
  untrusted, self-signed, and expired certificates are still rejected).
  OpenSSL does **not** read the macOS **Keychain**, so a root CA that exists
  *only* there — typically a corporate TLS-inspecting proxy — is not trusted.
  In that case build a bundle with the system roots plus the Keychain roots and
  point `SSL_CERT_FILE` at it (verification stays **on**; this only selects
  trust anchors):

  ```sh
  { cat /etc/ssl/cert.pem
    security find-certificate -a -p /Library/Keychains/System.keychain
  } > ~/.duckdb-salesforce-ca.pem
  export SSL_CERT_FILE=~/.duckdb-salesforce-ca.pem
  ```

  A live `ATTACH` that fails verification on macOS prints this hint in the
  error message.

CI validates build + the offline (mock) test suite on **linux_amd64,
windows_amd64, and osx_arm64** across DuckDB **v1.5.6, v2.0.0, and v2.0.1** —
all pass on all three platforms. v1.5.2-v1.5.5 are no longer part of
the matrix — see "Supported DuckDB versions" above.

## Build

```sh
git submodule update --init --recursive

# Standard DuckDB extension build (Linux/macOS):
make release            # or: make debug

# Run the offline (mock) test suite — never contacts Salesforce:
make test_release
```

On Windows without GNU `make`, configure DuckDB directly in a VS dev shell with
the vcpkg toolchain:

```
-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
-DVCPKG_TARGET_TRIPLET=x64-windows-static
```
then `cmake --build <build dir> --config Release`.

For a local MinGW/RTOOLS validation on Windows, use the dedicated script:

```powershell
pwsh -File scripts/build_rtools_local.ps1
```

This path uses RTOOLS compilers plus vcpkg `x64-mingw-static` for OpenSSL 3.
Do not rely on the OpenSSL bundled with RTOOLS itself; older RTOOLS installs can
provide OpenSSL 1.1.x, which is too old for the vendored `httplib`.

The build produces:

- `build/release/extension/salesforce/salesforce.duckdb_extension` — the
  **loadable** extension artifact (this is what you distribute/`LOAD`).
- `build/release/duckdb` — a DuckDB shell statically linked with the extension
  (handy for a quick check).

## Load the (unsigned) extension

A locally built artifact is **unsigned**, so DuckDB must be told to allow it:

```sql
SET allow_unsigned_extensions = true;          -- or CLI: duckdb -unsigned
LOAD '/path/to/salesforce.duckdb_extension';
```

(The statically linked `build/release/duckdb` shell already has it built in — no
`LOAD` needed there.)

## Quickstart (read-only)

```sql
-- Use a refresh-token OAuth Connected App (see docs/CONNECTED_APP.md).
ATTACH 'salesforce://myorg' AS sf (TYPE salesforce,
    client_id 'xxx', client_secret 'xxx', refresh_token 'xxx');

SELECT Id, Name FROM sf.Account WHERE Name = 'Acme' LIMIT 10;
```

See the [README](../README.md) for transport (`rest`/`bulk`/`auto`), quota
governor, COUNT pushdown, relationships, Tooling schema, and PK chunking.

## Security notes

- Credentials live only in memory for the session; they are never logged.
- TLS server-certificate verification is always on (no insecure build flag).
- The test suite is mock-only and requires no secrets; CI never contacts
  Salesforce.
