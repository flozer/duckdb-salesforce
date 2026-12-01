#pragma once

#include "duckdb.hpp"

namespace duckdb {

struct ProcessResult {
	int exit_code = -1;
	string stdout_data;
};

// Run argv[0] (looked up on PATH) with argv as its arguments. No shell is
// involved, stdin and stderr are /dev/null, and only stdout is captured.
// Throws IOException if the program is not found, cannot start, exceeds
// timeout_seconds, writes more than max_output bytes, or its output cannot be
// read. Error messages never include the output (it may carry credentials).
// exit_code is -1 if the child was killed by a signal or its exit status was
// unavailable; callers must treat that as failure.
ProcessResult RunProcess(const vector<string> &argv, int timeout_seconds, size_t max_output);

} // namespace duckdb
