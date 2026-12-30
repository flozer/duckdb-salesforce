# duckdb-salesforce v0.25.0

> **Filter correctness, client credentials auth, multi-currency conversion and
> translated picklist labels.** Minor release. Supported DuckDB set unchanged:
> **{v1.5.6, v2.0.0, v2.0.1}**. No new function and no write capability
> (28 functions, unchanged); two new settings and one new `auth_source`.
> **Includes v0.24.1**, which was prepared but never tagged; its full notes
> are in [`RELEASE_NOTES_v0.24.1.md`](RELEASE_NOTES_v0.24.1.md).

## Included from v0.24.1 (correctness)

Comparisons whose SOQL meaning differs from SQL are no longer trusted as
exact, so a query can no longer return rows its `WHERE` rejects:

| Predicate | SOQL behavior | Now |
|---|---|---|
| Text `=` (`Name = 'Acme'`) | Case-insensitive: also matches `ACME` | Pushed as a superset; DuckDB re-applies it |
| Text `<>` | Case-insensitive: would drop `ACME` for `<> 'Acme'` | Not pushed |
| Text `<`, `<=`, `>`, `>=`, `BETWEEN` | Ordered by the org collation | Not pushed |
| `<>` on a nillable field | Also returns NULLs | Pushed as a superset; DuckDB re-applies it |
| Datetime bound with fractional seconds | Literals carry whole seconds | Widened outward; DuckDB re-applies it |
| Range comparison on a boolean | No range semantics | Not pushed |

Id/reference, numeric, date and whole-second datetime comparisons are
unchanged. A query with such a residual filter no longer uses the transparent
`COUNT`/`MIN`/`MAX` pushdown (`COUNT(*) ... WHERE StageName = 'X'` now pages
the matching rows); `salesforce_aggregate()` keeps the count on the server
when a case-insensitive match is acceptable.

Pagination: a page with `done: false` and no `nextRecordsUrl` is an error
(it used to end the result silently), and a cursor that is not a
`/services/data/` path on the connected instance is refused.

## New in v0.25.0

### `auth_source 'client_credentials'`

The OAuth 2.0 client credentials flow, for servers and CI: no user login and
no refresh token. The connected app runs as the "Run As" user set in its
policies.

```sql
ATTACH 'salesforce://acme' AS sf (
  TYPE salesforce,
  auth_source   'client_credentials',
  client_id     'YOUR_CONSUMER_KEY',
  client_secret 'YOUR_CONSUMER_SECRET',
  login_url     'https://acme.my.salesforce.com'
);
```

- Each value comes from the option or, when absent, from `SF_CLIENT_ID`,
  `SF_CLIENT_SECRET` and `SF_LOGIN_URL`.
- `login_url` is required and must be the org's My Domain URL; Salesforce
  rejects the flow on `login.salesforce.com` / `test.salesforce.com`, and the
  extension refuses those hosts with a clear error.
- On a `401` the extension requests a new token (there is no refresh token).
- Secrets stay in memory and never appear in errors, as for the other sources.

### `sf_convert_currency` (multi-currency orgs)

`SET sf_convert_currency = true` selects currency fields as
`convertCurrency(Field)`, so every amount comes back in the user's currency
instead of each record's own currency.

### `sf_picklist_labels` (translated labels)

`SET sf_picklist_labels = true` selects picklist and multi-select picklist
fields as `toLabel(Field)`, so you get the label shown in the UI, in the
user's language, instead of the stored API value.

### Rules shared by both settings

- Default `false`; column names and types do not change.
- The returned value is not the stored value Salesforce filters on, so
  predicates on an affected field run in DuckDB (filter by the converted
  amount or by the label) and MIN/MAX on it are not pushed. Predicates on
  other fields push as usual.
- These reads use REST: `auto` stays on REST and a forced `bulk` fails with a
  clear error (Bulk API 2.0 support for these SOQL functions is not verified).
- Applies to catalog tables and `salesforce_scan`; parent relationship STRUCT
  fields are not affected.

## Considered and not shipped

From the same ODBForce review (design record
`docs/superpowers/specs/2026-12-30-odbforce-backport-design.md`), after
reading the current code:

- **Bulk row-count check**: Bulk streams rows as they arrive, so a mismatch
  could only be reported after rows were delivered, and a `COUNT()` taken
  before the job races with records changing meanwhile. Not shipped; use
  `sf_force_transport = 'rest'` on objects with restricted visibility.
- **Passive quota from `Sforce-Limit-Info`**: the governor already caches
  `/limits` (`sf_quota_cache_seconds`), and the header lacks the Bulk-job
  counter the governor checks. Little gain for less coverage.
- **gzip responses**: needs a new zlib dependency (OpenSSL is the only one
  today). Deferred until a user reports slow transfers.
- **Report Bridge beyond 2,000 rows**: on demand.

## Tests and docs

- New offline tests `salesforce_auth_client_credentials.test` and
  `salesforce_soql_wrappers.test`.
- EN/PT function manual: `client_credentials` in the `auth_source` section and
  a new `sf_convert_currency` / `sf_picklist_labels` section.

## Packaging notes

- Release assets are built against **DuckDB v1.5.6**, unchanged.
- v0.24.1 has no tag or GitHub Release; v0.24.0 and earlier remain untouched.

## Why v0.25.0 (minor)

New user-visible options (`auth_source 'client_credentials'`, two settings),
plus the v0.24.1 correctness changes, which change results only for queries
that were wrong before. The new settings default to off.

## Validation

**Local Windows build matrix** (`scripts/build_matrix.ps1`, MSVC 19.44, x64
Release), on the feature commit (identical source to the release commit,
which only adds release docs and the version bump):

| DuckDB ref | Files passed | Failed | Skipped | Assertions |
|---|---:|---:|---:|---:|
| v1.5.6 (`069cc9f9`) | 64 | 0 | 0 | 1823 |
| v2.0.0 (`d54cbbe3`) | 64 | 0 | 0 | 1823 |
| v2.0.1 (`8d78114e`) | 64 | 0 | 0 | 1823 |

**Live check:** not run (the local `.env` refresh token had expired). The
client credentials flow is covered offline through the token mock; the SOQL
`convertCurrency()` / `toLabel()` syntax follows the Salesforce SOQL reference.

### Official CI run record

`MainDistributionPipeline.yml` run
[52757050806](https://github.com/flozer/duckdb-salesforce/actions/runs/52757050806)
on `main` at `672bb70` (the release commit) completed successfully: **9/9
platform jobs passed**.

| Platform | DuckDB v1.5.6 | DuckDB v2.0.0 | DuckDB v2.0.1 |
|---|---:|---:|---:|
| `linux_amd64` | pass | pass | pass |
| `windows_amd64` | pass | pass | pass |
| `osx_arm64` | pass | pass | pass |

## Gates

- **Community update**: pending explicit C.5 GO.
