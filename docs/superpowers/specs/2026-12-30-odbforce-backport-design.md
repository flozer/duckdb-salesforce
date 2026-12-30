# Backport from ODBForce — proposal (2026-12-30)

Status: **PROPOSAL, awaiting maintainer approval.** Nothing implemented.

ODBForce (`D:\Dados\salesforce-odbc`, Rust ODBC driver) was ported from this
extension and documents where it deliberately deviates from it. This proposal
selects the deviations that fit duckdb-salesforce's scope (read-only,
correctness over pushdown, simplicity) and checks each one against the current
source (`main` at `5960fba`).

Out of scope by design, not proposed: writes (INSERT/UPDATE/UPSERT), query
result cache and incremental replica (DuckDB tables + `salesforce_delete_sync`
already cover it), MySQL gateway, ODBC packaging/DSN UI, local SQL engine
features.

---

## Track A — correctness fixes (patch release, recommended first)

Hard rule 6 applies: a filter may leave the residual set only with proof that
SOQL and DuckDB agree. Today `TranslateExpr` (`src/salesforce_soql.cpp:213-257`)
marks every `column <op> constant` comparison as **exact**, for every type.

### A1. Text equality is case-insensitive in SOQL
- `WHERE Name = 'Acme'` -> SOQL also returns `ACME`, `acme`. The residual is
  dropped, so DuckDB returns rows the SQL predicate rejects.
- Fix: for VARCHAR columns, `=` stays pushed (still a useful server-side
  prefilter) but `exact = false`, so DuckDB re-applies it.
- Ids are already handled (`CheckIdLiterals`); Id/reference `=` can stay exact
  only if proven (15/18-char Ids are case-sensitive in SOQL) — keep exact for
  `id`/`reference` field types, superset for all other text types.

### A2. `!=` / `<>` include NULLs in SOQL
- SOQL `Field != 'x'` returns records where `Field` is null; SQL excludes NULL.
- Fix: `!=` on any nullable field -> `exact = false` (superset). Non-nullable
  fields (describe `nillable=false`) may stay exact.

### A3. Text range comparisons use the org collation
- `Name > 'M'`, `BETWEEN` on text: SOQL orders by the org locale collation,
  DuckDB by bytes. The result can differ in both directions (not a superset).
- Fix: do not push `<`, `<=`, `>`, `>=`, BETWEEN on text types (residual only).

### A4. Timestamp/time literals with fractional seconds
- `SoqlLiteral` emits `2026-01-01T10:00:00.123Z`; SOQL datetime literals take
  whole seconds. Today that is an error or an unverified truncation.
- Fix: widen outward to whole seconds (`>=`/`>` floor, `<=`/`<` ceil,
  `=` -> `>= floor AND <= ceil`) and mark `exact = false`; whole-second
  values stay exact.

### A5. Boolean range comparisons
- `IsActive > false` and similar: never push range ops on BOOLEAN (residual).

**Tests (offline, mock):** one test file asserting the generated SOQL and that
the residual is kept (mock returns the superset rows: `ACME`, a NULL row, a
fractional-second row; assert DuckDB filters them out). **Live proof** (gated
`*_live.test`) for A1 and A2 against the real org, as rule 6 asks.

**Cost:** small, contained in `salesforce_soql.cpp`. Pushdown still happens;
only the residual is kept. Expected performance impact: negligible.

---

## Track B — robustness (same patch or next minor)

### B1. Pager hardening
- `nextRecordsUrl` is used verbatim (`src/salesforce_session.cpp:540`).
- Fix: (a) accept only a relative path under `/services/data/` (reject absolute
  URLs to another host, so the bearer token is never sent elsewhere);
  (b) `done:false` without `nextRecordsUrl` -> error, not a silent short result.
- Applies to `salesforce_scan.cpp`, `salesforce_session.cpp`,
  `salesforce_delete_sync.cpp`.

### B2. Bulk row-count check
- A Bulk job can return fewer rows than REST on objects with
  permission-filtered visibility. Today Bulk rows are trusted.
- Fix: compare the job's `numberRecordsProcessed` with the rows actually
  streamed at end of job; on mismatch raise a clear error that names
  `sf_transport='rest'` as the workaround. (ODBForce falls back to REST before
  delivering rows; we stream, so an error at the end is the safe option without
  buffering.)

### B3. Passive quota tracking (`Sforce-Limit-Info`)
- The governor calls `/limits` (`salesforce_session.cpp:124`), which itself
  costs an API call.
- Fix: parse `Sforce-Limit-Info: api-usage=N/M` from every response already
  received and use it as the governor's view when fresh; call `/limits` only
  when no recent header exists. No behavior change for the user; fewer calls.

---

## Track C — new read features (minor release, each opt-in)

### C1. Multi-currency: `convertCurrency()`
- Option on ATTACH or setting `sf_convert_currency` (default off): currency
  fields are selected as `convertCurrency(Field)`, returning the user's
  currency. Documents the existing gap: without it, multi-currency orgs return
  mixed currencies in one column (add `CurrencyIsoCode` hint to docs).

### C2. Picklist labels: `toLabel()`
- Setting `sf_picklist_labels` (default off): picklist fields are selected as
  `toLabel(Field)` (translated label). Filters on those fields stay residual
  when labels are on (label != stored value).

### C3. `client_credentials` auth
- New `auth_source`/flow for the OAuth Client Credentials flow (connected app
  with a run-as user; no refresh token, no user login). Fits server/CI use.
  Re-acquired on 401 like JWT. Docs + mock test.

### C4. Report Bridge beyond 2,000 rows
- Today reports are a validation sample (`kReportMaxRows = 2000`,
  `src/salesforce_report*.cpp:134`).
- Option: split by `CreatedDate` ranges (report filter), up to N runs, and
  verify the pieces add up to the report's grand total; otherwise error.
  Larger effort; only if Report Bridge usage justifies it.

### C5. gzip responses
- Send `Accept-Encoding: gzip` and decompress (needs zlib; DuckDB already
  vendors miniz/zlib — confirm usable from the extension before committing).
  Gains on large REST pages and Bulk CSV.

---

## Considered and not proposed
- **Single-flight token refresh**: each parallel Bulk thread owns its own
  session (`salesforce_scan.cpp:816-818`), so there is no shared-token race;
  gain would be a few token requests. Skip.
- **Explicit `NULLS FIRST/LAST`**: we do not push ORDER BY. Revisit only if
  ORDER BY pushdown is ever added.
- **HTTP proxy option**: no user request yet; add when asked.
- **429 not retried** (ODBForce): we retry 429 with backoff, which is the
  documented Salesforce guidance. Keep ours.

## Proposed release plan
1. **v0.24.1** — Track A (A1-A5) + B1. Correctness patch; live proof for A1/A2.
2. **v0.25.0** — B2, B3, C1, C2, C3 (+ C5 if zlib is available cleanly).
3. **Later / on demand** — C4.

Each step follows the normal release sequence (local 3-ref matrix, CI 9/9,
GO for tag, C.5 GO for community).
