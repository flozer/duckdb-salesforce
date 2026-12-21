# duckdb-salesforce v0.24.0

> **New credential source: `auth_source 'sf_cli'` reads credentials from an
> existing Salesforce CLI login.** Minor release. Supported DuckDB set
> unchanged: **{v1.5.6, v2.0.0, v2.0.1}**. No new function and no write
> capability (28 functions, unchanged). Contributed by
> [@connordouglashanna](https://github.com/connordouglashanna) in
> [PR #103](https://github.com/flozer/duckdb-salesforce/pull/103), closing
> [issue #99](https://github.com/flozer/duckdb-salesforce/issues/99).

## What changed

- **`auth_source 'sf_cli'`**. If you already use the Salesforce CLI (`sf`),
  you no longer need a connected app, a refresh token in SQL or an exported
  `SF_SFDX_AUTH_URL`:

  ```sql
  ATTACH 'salesforce://my-dev-org' AS sf (TYPE salesforce, auth_source 'sf_cli');
  ```

  The part of the path after `salesforce://` is the CLI org alias or username.
  On each `ATTACH` the extension runs
  `sf org auth show-sfdx-auth-url --target-org <org> --json`, reads the auth
  URL from its output in memory, and continues exactly as with
  `auth_source 'sfdx_url'`. Nothing is written to disk or to the environment,
  and token refreshes reuse the in-memory refresh token without running the
  CLI again.

  Requirements and limits:

  - `sf` must be on the `PATH` of the process running DuckDB.
  - The org must be authorized with a web login (`sf org login web`). For a
    JWT login, use `auth_source 'jwt'`.
  - The org must be named explicitly; the CLI's default org is not used. The
    name may contain only letters, digits, `.`, `_`, `@` and `-`, and must not
    start with `-`.
  - Refused when `enable_external_access` is `false`, because it starts a
    local process. `login_url` is ignored.
  - **macOS and Linux only for now.** On Windows `ATTACH` fails with
    "not supported on Windows yet".
  - Each `ATTACH` gives up after 30 seconds.

- **Process-execution rules** (`SECURITY.md`). The CLI is started with
  `posix_spawn`, a fixed argument list and no shell. stdin and stderr are
  `/dev/null`, the pipe is close-on-exec (atomically via `pipe2` on Linux),
  and the captured output (which holds
  credentials) never appears in an error message. A child killed by a signal is
  reported as such.
- **`salesforce_scan` self-description fixed.** `duckdb_functions()` now names
  the real optional parameter, `filter`, and its example uses it. The previous
  text named a `where` parameter that does not exist.
- **Tests.** Offline coverage of `sf_cli` through the mock hook
  `sf_mock_sf_cli_output`, and a gated live test,
  `salesforce_sf_cli_live.test`. Offline tests no longer skip on errors that
  contain "HTTP" ([#98](https://github.com/flozer/duckdb-salesforce/issues/98),
  PR #102): such errors now fail the test.
- **Docs.** EN/PT function manual and usage guide document `sf_cli`. The public
  docs were refreshed for v0.23.1 with EN/PT parity restored (PR #104).

## Build fix found in validation

The contributed process runner did not compile on **macOS with DuckDB
v2.0.x**. DuckDB v2.0's `duckdb/common/helper.hpp` redefines `__restrict` as
`__restrict__` on `__APPLE__`, which makes the SDK's `<spawn.h>` invalid C++
when it is parsed after a DuckDB header. `src/salesforce_process.cpp` now
includes the POSIX headers first (`8664895`). v1.5.6 was not affected.

## Packaging notes

- Release assets are built against **DuckDB v1.5.6**, unchanged.
- DuckDB v2.0.0 / v2.0.1 users build from source against their ref, or install
  from the DuckDB community registry after the separate maintainer-approved
  descriptor update.
- Published v0.23.1 and earlier tags and releases remain untouched.

## Why v0.24.0 (minor)

A new user-visible `ATTACH` option value (`auth_source 'sf_cli'`). No behavior
change for existing credential sources and no supported-version change.

## Validation

**Local Windows build matrix** (`scripts/build_matrix.ps1`, MSVC 19.44, x64
Release), on PR #103 merged onto `main`:

| DuckDB ref | Files passed | Failed | Skipped | Assertions |
|---|---:|---:|---:|---:|
| v1.5.6 (`069cc9f9`) | 61 | 0 | 0 | 1739 |
| v2.0.0 (`d54cbbe3`) | 61 | 0 | 0 | 1739 |
| v2.0.1 (`8d78114e`) | 61 | 0 | 0 | 1739 |

The process runner itself is POSIX-only, so the Windows matrix covers the
`sf_cli` option validation and output parsing through the mock hook; the
runner is compiled by the Linux and macOS CI jobs below. No offline test starts
a real `sf` process; that path is covered only by the gated live test.

### Official CI run record

`MainDistributionPipeline.yml` run
[50816118085](https://github.com/flozer/duckdb-salesforce/actions/runs/50816118085)
on `main` at `cb17a5c` (the release commit) completed successfully: **9/9
platform jobs passed**. The PR #103 validation run
[50807518744](https://github.com/flozer/duckdb-salesforce/actions/runs/50807518744)
on `validate/pr-103` at `dcff6d7` was also 9/9.

| Platform | DuckDB v1.5.6 | DuckDB v2.0.0 | DuckDB v2.0.1 |
|---|---:|---:|---:|
| `linux_amd64` | pass | pass | pass |
| `windows_amd64` | pass | pass | pass |
| `osx_arm64` | pass | pass | pass |

## Gates

- **Community update**: pending explicit C.5 GO. The live community descriptor
  continues to serve v0.23.1 until a separate maintainer-approved submission.
