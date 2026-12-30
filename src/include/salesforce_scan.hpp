#pragma once

#include "duckdb.hpp"
#include "duckdb/function/table_function.hpp"
#include "salesforce_auth.hpp"
#include "salesforce_config.hpp"
#include "salesforce_describe.hpp"
#include "salesforce_diag.hpp" // DiagExplainItem (explain capture)

namespace duckdb {

// Bind data for a catalog-driven sObject scan. Built by the table catalog
// entry's GetScanFunction; the scan runs the SOQL query (#6) and decodes the
// records (#7) into the output chunk. v0.1: always SELECT <all queryable
// fields> FROM <object> — no pushdown (#9).
struct SalesforceScanBindData : public FunctionData {
	SalesforceConfig config;
	SalesforceTokenSet token; // obtained at ATTACH, reused here
	string object;
	vector<SalesforceField> fields; // queryable fields, in column order
	vector<string> column_names;
	vector<LogicalType> column_types;
	// Pushed-down SOQL WHERE (set by pushdown_complex_filter; #9). Empty => none.
	string pushed_where;
	// Query-cost diagnostics (#v0.4 §4): how many conjunctive filters were
	// pushed to SOQL vs left residual for DuckDB. Set by pushdown_complex_filter.
	int64_t pushed_filter_count = 0;
	int64_t residual_filter_count = 0;
	// Owning ATTACH alias + per-filter explain capture (#v1.6 query_explain).
	// Diagnostic-only: written by pushdown, never read by the scan path.
	string catalog_alias;
	vector<DiagExplainItem> explain_filters;
	// The pushdown hook may fire more than once with a re-presented residual
	// filter; capture the explain items only on the first non-empty call.
	bool explain_captured = false;
	// Transparent aggregate pushdown (P1.2a/P1.2b/P1.3): set by the optimizer
	// extension (salesforce_agg_optimizer.cpp) when a supported no-group
	// aggregate sits DIRECTLY on this Get with every conjunct already pushed to
	// SOQL. Consumed at InitGlobal: the scan runs ONE server-side aggregate
	// query and emits its single result row instead of paging records. Empty =>
	// normal row scan (the always-correct fallback). The Get's
	// returned_types/names are rebuilt to the aggregate outputs by the
	// optimizer, so this vector's order IS the Get's output order.
	struct SalesforcePushedAggregate {
		string func;     // COUNT | COUNT_DISTINCT | MIN | MAX (SOQL function name)
		string field;    // field API name (top-level, non-relationship, non-blob)
		string out_name; // output column name preserved from the bound plan
		// Decode surface: a copy of the source describe field with its name set
		// to the SOQL alias (a0, a1, ...), so the scan can emit the aggregate
		// record through AppendJsonValue. COUNT terms carry a BIGINT field.
		SalesforceField emit;
	};
	vector<SalesforcePushedAggregate> pushed_aggregates;
	// Raw user SOQL predicate (salesforce_scan(catalog, object, where) user
	// function; cycle 2 backlog B): appended to pushed_where at InitGlobal.
	// Validated at bind (no ';', no nested SELECT, <= 4000 chars). Empty for
	// catalog-table scans.
	string raw_where;

	unique_ptr<FunctionData> Copy() const override;
	bool Equals(const FunctionData &other) const override;
};

// Mark the fields a scan selects through a SOQL function (sf_convert_currency:
// convertCurrency() on currency fields; sf_picklist_labels: toLabel() on
// picklist / multipicklist fields). Marked fields lose filterable/sortable so
// no predicate or aggregate on them is pushed. Top-level fields only.
void ApplySoqlWrappers(ClientContext &context, vector<SalesforceField> &fields);

// The catalog scan TableFunction. Used only via the catalog (bind_data is
// pre-built by GetScanFunction); calling it standalone is unsupported.
TableFunction GetSalesforceScanFunction();

// User-callable scan (cycle 2 backlog B): salesforce_scan(catalog, object
// [, where]) with per-call named-parameter overrides (query_mode/transport/
// chunks). Schema from the sObject describe at bind (flat fields; no
// relationship STRUCT expansion - use catalog tables for that). Plan
// pushdown + safety rules identical to catalog tables.
TableFunction GetSalesforceScanUserFunction();

// Bind-time builder for the user-callable scan (implemented in
// salesforce_scan_user.cpp): creds from the attached catalog, describe at
// bind, per-call overrides, raw where validated.
unique_ptr<SalesforceScanBindData> BuildUserScanBindData(ClientContext &context, TableFunctionBindInput &input);

} // namespace duckdb
