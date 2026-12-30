# duckdb-salesforce v0.24.1

> **Not tagged; ships in [v0.25.0](RELEASE_NOTES_v0.25.0.md).** These notes
> record the correctness patch and its own validation.

> **Correctness patch: filters whose SOQL meaning differs from SQL are no
> longer trusted as exact.** Supported DuckDB set unchanged:
> **{v1.5.6, v2.0.0, v2.0.1}**. No new function, no new setting and no write
> capability (28 functions, unchanged).

## What changed

### Predicate pushdown (correctness)

Until v0.24.0 every `column <op> constant` comparison was pushed to SOQL as
**exact**: DuckDB dropped its own filter and trusted the rows Salesforce
returned. Some SOQL comparisons do not mean the same as SQL, so a query could
return rows its `WHERE` rejects. From v0.24.1:

| Predicate | SOQL behavior | v0.24.1 |
|---|---|---|
| Text `=` (`Name = 'Acme'`) | Case-insensitive: also matches `ACME` | Pushed as a superset; DuckDB re-applies it |
| Text `<>` | Case-insensitive: would drop `ACME` for `<> 'Acme'` | Not pushed |
| Text `<`, `<=`, `>`, `>=`, `BETWEEN` | Ordered by the org collation, not by bytes | Not pushed |
| `<>` on a nillable field | Also returns records where the field is NULL | Pushed as a superset; DuckDB re-applies it |
| Datetime bound with fractional seconds | Literals carry whole seconds only | Widened outward to whole seconds; DuckDB re-applies it |
| Range comparison on a boolean | No range semantics | Not pushed |

"Text" means string, picklist, textarea, email, phone, url and the other
VARCHAR-mapped types, **except Id and reference fields**, whose comparisons are
unchanged. Numeric, date and whole-second datetime comparisons are unchanged
and stay exact.

**Performance note.** A superset filter still reaches Salesforce, so the rows
downloaded are about the same. What changes is that a query with a residual
filter is no longer eligible for the transparent `COUNT`/`MIN`/`MAX` pushdown:
`SELECT COUNT(*) FROM sf.Opportunity WHERE StageName = 'Closed Won'` now pages
the matching records instead of running one `SELECT COUNT()`. When the
case-insensitive match is acceptable, keep the count on the server with
`salesforce_aggregate('sf', 'Opportunity', 'COUNT(Id)', 'StageName = ''Closed Won''')`.

`salesforce_query_cost()` and `salesforce_query_explain()` show these filters
as `pushed` **and** `residual` (the `pushed_filters` counter counts only exact
filters, as before for `IN`/`LIKE`/`OR`).

### Pagination hardening

- A query page with `done: false` and no `nextRecordsUrl` is now an error. It
  used to end the result silently, which could return fewer rows than exist.
- A `nextRecordsUrl` must be a `/services/data/` path on the connected
  instance. Anything else (an absolute URL, another host) is refused, so the
  bearer token is never sent elsewhere.

Both apply to catalog scans, `salesforce_scan`, `salesforce_query`,
`salesforce_deleted_ids` and the Tooling schema path.

### Where these came from

The rules were ported from ODBForce, a sibling Salesforce ODBC driver built on
this extension's design, which documents them as deliberate deviations (design
record: `docs/superpowers/specs/2026-12-30-odbforce-backport-design.md`).

## Tests and docs

- New offline test `test/sql/salesforce_pushdown_semantics.test`: the mock
  returns every row, so each case asserts the generated SOQL **and** that
  DuckDB filters the superset rows out; it also covers both pagination errors.
- Five existing tests used a text `=` to exercise exact-pushdown paths
  (`COUNT` pushdown, query cost, query explain, Tooling filterability). They
  now use an Id or numeric predicate, or assert the new residual behavior.
- EN/PT function manual, "Pushdown reference", updated.

## Packaging notes

- Release assets are built against **DuckDB v1.5.6**, unchanged.
- Published v0.24.0 and earlier tags and releases remain untouched.

## Why v0.24.1 (patch)

A correctness fix with no new option, function or supported-version change.
Results change only for queries that were wrong before.

## Validation

**Local Windows build matrix** (`scripts/build_matrix.ps1`, MSVC 19.44, x64
Release), on `main` at `390ffcb`:

| DuckDB ref | Files passed | Failed | Skipped | Assertions |
|---|---:|---:|---:|---:|
| v1.5.6 (`069cc9f9`) | 62 | 0 | 0 | 1776 |
| v2.0.0 (`d54cbbe3`) | 62 | 0 | 0 | 1776 |
| v2.0.1 (`8d78114e`) | 62 | 0 | 0 | 1776 |

**Live check:** not run. The local `.env` refresh token had expired
(`invalid_grant`) when this release was prepared. The change only adds
residual filtering (DuckDB re-checks rows it used to trust), so it cannot drop
a row a correct query should return.

### Official CI run record

`MainDistributionPipeline.yml` run
[52750661726](https://github.com/flozer/duckdb-salesforce/actions/runs/52750661726)
on `main` at `3d0a48f` (the release commit) completed successfully: **9/9
platform jobs passed**.

| Platform | DuckDB v1.5.6 | DuckDB v2.0.0 | DuckDB v2.0.1 |
|---|---:|---:|---:|
| `linux_amd64` | pass | pass | pass |
| `windows_amd64` | pass | pass | pass |
| `osx_arm64` | pass | pass | pass |

## Gates

- **Community update**: pending explicit C.5 GO.
