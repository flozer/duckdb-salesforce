// Salesforce ATTACH configuration parsing + validation (issue #2).
//
// Turns the ATTACH path + option map into a validated SalesforceConfig, or
// throws a clear exception. Offline except for auth_source 'sf_cli', which runs
// the Salesforce CLI to read the org's auth URL. No token persistence, and no
// secret value ever appears in an error message.

#include "salesforce_config.hpp"
#include "salesforce_duckdb_compat.hpp"
#include "salesforce_json.hpp"
#include "salesforce_process.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/parser/parsed_data/attach_info.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace duckdb {

static constexpr const char *kScheme = "salesforce://";

// Resolve an environment variable for auth (#v1.0 Auth UX). TEST-ONLY: when the
// `sf_mock_env` setting is set ("NAME=value;NAME2=value2"), it overrides the OS
// environment so the offline suite can exercise env/sfdx_url auth without
// touching the real environment. Returns false (out untouched) if absent.
// The value is a secret — never logged.
static bool EnvLookup(ClientContext &context, const char *name, string &out) {
	Value mv;
	if (context.TryGetCurrentSetting("sf_mock_env", mv) && !mv.IsNull()) {
		string blob = mv.ToString();
		string probe = blob;
		StringUtil::LTrim(probe);
		StringUtil::RTrim(probe);
		// Only treat sf_mock_env as an override when it is non-empty. The
		// setting defaults to "" (non-null), so an empty value MUST fall
		// through to the real OS environment — otherwise env/sfdx_url/jwt auth
		// would be dead outside the offline tests that set this hook.
		if (!probe.empty()) {
			for (auto &entry : StringUtil::Split(blob, ';')) {
				auto eq = entry.find('=');
				if (eq == string::npos) {
					continue;
				}
				string k = entry.substr(0, eq);
				StringUtil::LTrim(k);
				StringUtil::RTrim(k);
				if (k == name) {
					out = entry.substr(eq + 1);
					return !out.empty();
				}
			}
			return false; // mock active but this var absent
		}
		// empty sf_mock_env -> fall through to the real OS environment
	}
	const char *v = std::getenv(name);
	if (v == nullptr || v[0] == '\0') {
		return false;
	}
	out = v;
	return true;
}

// Required env var: clear, secret-free error naming ONLY the variable.
static string RequireEnv(ClientContext &context, const char *name) {
	string v;
	if (!EnvLookup(context, name, v)) {
		throw BinderException("salesforce ATTACH: missing required environment variable '%s'.", name);
	}
	return v;
}

// StringUtil::Trim mutates in place and returns void; this returns a trimmed
// copy so it can be used in expressions.
static string Trimmed(string s) {
	StringUtil::LTrim(s);
	StringUtil::RTrim(s);
	return s;
}

// Required-option helper: present AND non-empty (after trim). Never echoes
// the value — only the key — so this is safe for the secret options.
static string RequireOption(const case_insensitive_map_t<string> &opts, const char *key) {
	auto it = opts.find(key);
	if (it == opts.end() || Trimmed(it->second).empty()) {
		throw BinderException("salesforce ATTACH: missing required option '%s'. Expected: "
		                      "ATTACH 'salesforce://<org>' (client_id '...', refresh_token '...' "
		                      "[, client_secret '...']).",
		                      key);
	}
	return it->second;
}

// Option if present and non-empty, else the environment variable; never echoes
// the value (safe for secrets).
static string OptionOrEnv(const case_insensitive_map_t<string> &opts, ClientContext &context, const char *key,
                          const char *env) {
	auto it = opts.find(key);
	if (it != opts.end() && !Trimmed(it->second).empty()) {
		return Trimmed(it->second);
	}
	string v;
	if (EnvLookup(context, env, v) && !Trimmed(v).empty()) {
		return Trimmed(v);
	}
	throw BinderException("salesforce ATTACH: missing '%s' (set the option or the %s environment variable).", key, env);
}

// login_url must be an absolute https:// URL with a host. The value is not a
// secret, so it is safe to include in the error message.
static void ValidateLoginUrl(const string &url) {
	static const string kHttps = "https://";
	if (!StringUtil::StartsWith(StringUtil::Lower(url), kHttps) || url.size() <= kHttps.size()) {
		throw BinderException("salesforce ATTACH: 'login_url' must be an absolute https:// URL "
		                      "(got: '%s').",
		                      url);
	}
}

// api_version accepts "vNN.N" or "NN.N" (case-insensitive 'v'); returns the
// normalised "vNN.N" form. Not a secret — safe to echo on error.
static string NormaliseApiVersion(const string &raw) {
	string v = Trimmed(raw);
	size_t i = 0;
	if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) {
		i = 1;
	}
	bool seen_digit = false, seen_dot = false, digit_after_dot = false;
	for (size_t p = i; p < v.size(); p++) {
		char c = v[p];
		if (std::isdigit(static_cast<unsigned char>(c))) {
			if (seen_dot) {
				digit_after_dot = true;
			} else {
				seen_digit = true;
			}
		} else if (c == '.' && !seen_dot && seen_digit) {
			seen_dot = true;
		} else {
			seen_digit = false; // force the failure below
			break;
		}
	}
	if (!seen_digit || !seen_dot || !digit_after_dot) {
		throw BinderException("salesforce ATTACH: 'api_version' must look like 'vNN.N' or 'NN.N' "
		                      "(got: '%s').",
		                      raw);
	}
	return "v" + v.substr(i);
}

// Parse a SFDX auth URL "force://<clientId>:<clientSecret>:<refreshToken>@<host>"
// into the config. `source` names where the URL came from, for the error
// message. NEVER echoes the URL or any component on error.
static void ParseSfdxAuthUrl(const string &url, SalesforceConfig &cfg, const char *source) {
	static const string kForce = "force://";
	auto fail = [source]() {
		throw BinderException("salesforce ATTACH: %s is not a valid SFDX auth URL "
		                      "(expected force://<clientId>:<clientSecret>:<refreshToken>@<instance>).",
		                      source);
	};
	if (!StringUtil::StartsWith(url, kForce)) {
		fail();
	}
	string rest = url.substr(kForce.size());
	auto at = rest.rfind('@'); // host has no '@'; tokens don't either
	if (at == string::npos) {
		fail();
	}
	string creds = rest.substr(0, at);
	string host = Trimmed(rest.substr(at + 1));
	while (!host.empty() && host.back() == '/') {
		host.pop_back();
	}
	if (host.empty()) {
		fail();
	}
	// creds = clientId : clientSecret : refreshToken (clientSecret may be empty)
	auto p1 = creds.find(':');
	auto p2 = (p1 == string::npos) ? string::npos : creds.find(':', p1 + 1);
	if (p1 == string::npos || p2 == string::npos) {
		fail();
	}
	cfg.client_id = creds.substr(0, p1);
	cfg.client_secret = creds.substr(p1 + 1, p2 - p1 - 1);
	cfg.refresh_token = creds.substr(p2 + 1);
	if (cfg.client_id.empty() || cfg.refresh_token.empty()) {
		fail();
	}
	cfg.login_url = "https://" + host;
	ValidateLoginUrl(cfg.login_url);
}

// --- auth_source 'sf_cli' ---------------------------------------------------

static constexpr int kSfCliTimeoutSeconds = 30;
static constexpr size_t kSfCliMaxOutput = 1 << 20; // the JSON is ~1.5 KB

// The org becomes a process argument (and, on Windows, passes through cmd.exe
// for sf.cmd), so only a strict allowlist is accepted.
static void ValidateSfCliOrg(const string &org) {
	bool ok = !org.empty() && org[0] != '-'; // A leading '-' would be read as a flag.
	for (char c : org) {
		ok = ok && (StringUtil::CharacterIsAlphaNumeric(c) || c == '.' || c == '_' || c == '@' || c == '-');
	}
	if (!ok) {
		throw BinderException("salesforce ATTACH (sf_cli): org '%s' may contain only letters, digits, '.', '_', "
		                      "'@' and '-', and must not start with '-'.",
		                      org);
	}
}

// The CLI's error messages contain newlines and tabs; make them one line.
static string OneLine(const string &s) {
	string out;
	for (char c : s) {
		if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
			out += c;
		} else if (!out.empty() && out.back() != ' ') {
			out += ' ';
		}
	}
	StringUtil::RTrim(out);
	return out;
}

// Run `sf org auth show-sfdx-auth-url` for `org`. TEST-ONLY: when
// `sf_mock_sf_cli_output` is set, its value is returned as the CLI's output
// (exit code = its JSON "status") instead of running the CLI.
static ProcessResult RunSfCli(ClientContext &context, const string &org) {
	Value mock;
	if (context.TryGetCurrentSetting("sf_mock_sf_cli_output", mock) && !mock.IsNull() && !mock.ToString().empty()) {
		ProcessResult canned;
		canned.stdout_data = mock.ToString();
		canned.exit_code = static_cast<int>(sfjson::GetInt(canned.stdout_data, "status", 0));
		return canned;
	}
	return RunProcess({"sf", "org", "auth", "show-sfdx-auth-url", "--target-org", org, "--json"}, kSfCliTimeoutSeconds,
	                  kSfCliMaxOutput);
}

// Ask the Salesforce CLI for the org's SFDX auth URL. The CLI's output holds
// the URL, so it is never included in an error: only the exit code and the
// CLI's JSON error name/message are.
static string SfCliAuthUrl(ClientContext &context, const string &org) {
	// Fail closed: a setting that can't be read counts as false.
	Value access;
	if (!context.TryGetCurrentSetting("enable_external_access", access) || access.IsNull() ||
	    !access.GetValue<bool>()) {
		throw PermissionException("salesforce ATTACH (sf_cli): running the Salesforce CLI is disabled unless "
		                          "enable_external_access is true.");
	}
	ValidateSfCliOrg(org);

	ProcessResult cli = RunSfCli(context, org);
	if (cli.exit_code != 0) {
		string name = sfjson::GetString(cli.stdout_data, "name");
		string message = OneLine(sfjson::GetString(cli.stdout_data, "message"));
		string detail = name.empty() ? "" : ": " + name + (message.empty() ? "" : " - " + message);
		throw BinderException("salesforce ATTACH (sf_cli): 'sf org auth show-sfdx-auth-url' failed (exit %d)%s",
		                      cli.exit_code, detail);
	}
	string url = sfjson::GetString(sfjson::ExtractObject(cli.stdout_data, "result"), "sfdxAuthUrl");
	if (url.empty()) {
		throw BinderException("salesforce ATTACH (sf_cli): the Salesforce CLI returned no auth URL for org '%s'.", org);
	}
	return url;
}

// Read a PEM private-key file into memory. The PATH is not a secret (safe to
// echo on error); the CONTENTS are SENSITIVE and never logged. Only unencrypted
// PKCS#1/PKCS#8 PEM is supported — an encrypted key is rejected with a clear,
// secret-free message.
static string LoadPrivateKeyFile(const string &pathv) {
	std::ifstream f(pathv, std::ios::binary);
	if (!f) {
		throw BinderException("salesforce ATTACH (jwt): cannot open private key file '%s'.", pathv);
	}
	std::stringstream ss;
	ss << f.rdbuf();
	string pem = ss.str();
	if (pem.find("-----BEGIN") == string::npos) {
		throw BinderException("salesforce ATTACH (jwt): file '%s' is not a PEM private key.", pathv);
	}
	if (pem.find("ENCRYPTED") != string::npos) {
		throw BinderException("salesforce ATTACH (jwt): encrypted private keys are not supported; "
		                      "provide an unencrypted PKCS#1/PKCS#8 PEM key (file '%s').",
		                      pathv);
	}
	return pem;
}

SalesforceConfig SalesforceConfig::ParseAndValidate(const string &path, AttachInfo &info, ClientContext &context) {
	SalesforceConfig cfg;

	// --- path: salesforce://<org> ------------------------------------------
	if (!StringUtil::StartsWith(StringUtil::Lower(path), kScheme)) {
		throw BinderException("salesforce ATTACH: path must start with 'salesforce://' "
		                      "(got: '%s').",
		                      path);
	}
	cfg.org = Trimmed(path.substr(string(kScheme).size()));
	if (cfg.org.empty()) {
		throw BinderException("salesforce ATTACH: missing org in path. Expected "
		                      "'salesforce://<org>' (e.g. 'salesforce://production').");
	}

	// --- options: lower-case keys, reject unknowns (helps catch typos) -----
	case_insensitive_map_t<string> opts;
	for (auto &kv : info.options) {
		const string &key = kv.first;
		if (StringUtil::CIEquals(key, "type")) {
			continue; // DuckDB routing key
		}
		if (!StringUtil::CIEquals(key, "auth_source") && !StringUtil::CIEquals(key, "client_id") &&
		    !StringUtil::CIEquals(key, "client_secret") && !StringUtil::CIEquals(key, "refresh_token") &&
		    !StringUtil::CIEquals(key, "username") && !StringUtil::CIEquals(key, "private_key_file") &&
		    !StringUtil::CIEquals(key, "login_url") && !StringUtil::CIEquals(key, "api_version") &&
		    !StringUtil::CIEquals(key, "query_mode") && !StringUtil::CIEquals(key, "transport") &&
		    !StringUtil::CIEquals(key, "bulk_chunks") && !StringUtil::CIEquals(key, "read_only")) {
			throw BinderException("salesforce ATTACH: unknown option '%s'. Valid options: "
			                      "auth_source, client_id, client_secret, refresh_token, "
			                      "username, private_key_file, login_url, api_version, "
			                      "query_mode, transport, bulk_chunks, read_only.",
			                      key);
		}
		// read_only: accepted and ignored (consumer feedback P5a). The
		// extension is read-only by design — every mutating catalog operation
		// throws — so the flag is a no-op kept for policy standardization
		// (sources that always attach READ_ONLY).
		opts[key] = kv.second.ToString();
	}

	// --- auth_source: where the credentials come from (#v1.0 Auth UX) ------
	string auth_source = "options";
	auto as_it = opts.find("auth_source");
	if (as_it != opts.end() && !Trimmed(as_it->second).empty()) {
		auth_source = StringUtil::Lower(Trimmed(as_it->second));
	}

	if (auth_source == "options") {
		cfg.client_id = RequireOption(opts, "client_id");
		// Optional: public connected apps (e.g. the Salesforce CLI) have no secret;
		// ExchangeRefreshToken then omits the parameter (#95).
		auto secret_it = opts.find("client_secret");
		if (secret_it != opts.end()) {
			cfg.client_secret = Trimmed(secret_it->second);
		}
		cfg.refresh_token = RequireOption(opts, "refresh_token");
		auto login_it = opts.find("login_url");
		if (login_it != opts.end() && !Trimmed(login_it->second).empty()) {
			cfg.login_url = Trimmed(login_it->second);
			ValidateLoginUrl(cfg.login_url);
		} else {
			cfg.login_url = kDefaultLoginUrl;
		}
	} else if (auth_source == "env") {
		// SF_CLIENT_ID / SF_REFRESH_TOKEN [+ SF_CLIENT_SECRET, SF_LOGIN_URL].
		cfg.client_id = RequireEnv(context, "SF_CLIENT_ID");
		EnvLookup(context, "SF_CLIENT_SECRET", cfg.client_secret); // optional (public clients, #95)
		cfg.refresh_token = RequireEnv(context, "SF_REFRESH_TOKEN");
		string login;
		if (EnvLookup(context, "SF_LOGIN_URL", login)) {
			cfg.login_url = Trimmed(login);
			ValidateLoginUrl(cfg.login_url);
		} else {
			cfg.login_url = kDefaultLoginUrl;
		}
	} else if (auth_source == "sfdx_url") {
		// SFDX auth URL from SF_SFDX_AUTH_URL.
		ParseSfdxAuthUrl(RequireEnv(context, "SF_SFDX_AUTH_URL"), cfg, "SF_SFDX_AUTH_URL");
	} else if (auth_source == "sf_cli") {
		// The org from the ATTACH path is the CLI's --target-org (alias or
		// username). From here on it is the same refresh-token flow as sfdx_url.
		ParseSfdxAuthUrl(SfCliAuthUrl(context, cfg.org), cfg, "the auth URL from the Salesforce CLI");
	} else if (auth_source == "jwt") {
		// JWT bearer flow (#v1.0 Auth UX cut 2): no client_secret / refresh
		// token. iss=client_id, sub=username, signed with a local PEM key.
		cfg.auth_method = SalesforceAuthMethod::kJwt;
		cfg.client_id = RequireOption(opts, "client_id");
		cfg.username = RequireOption(opts, "username");
		// Key PATH: inline private_key_file option, else SF_JWT_KEY_FILE env.
		// Docs recommend the env var for pipelines; inline is for local dev.
		string key_path;
		auto pk_it = opts.find("private_key_file");
		if (pk_it != opts.end() && !Trimmed(pk_it->second).empty()) {
			key_path = Trimmed(pk_it->second);
		} else if (!EnvLookup(context, "SF_JWT_KEY_FILE", key_path)) {
			throw BinderException("salesforce ATTACH (jwt): set 'private_key_file' or the "
			                      "SF_JWT_KEY_FILE environment variable to a PEM private key path.");
		}
		cfg.private_key = LoadPrivateKeyFile(Trimmed(key_path));
		auto login_it = opts.find("login_url");
		if (login_it != opts.end() && !Trimmed(login_it->second).empty()) {
			cfg.login_url = Trimmed(login_it->second);
			ValidateLoginUrl(cfg.login_url);
		} else {
			cfg.login_url = kDefaultLoginUrl;
		}
	} else if (auth_source == "client_credentials") {
		// OAuth client credentials flow: the connected app runs as its configured
		// "Run As" user; no refresh token, no user login. Salesforce only accepts
		// it on the org's My Domain URL, so login_url is required. Each value comes
		// from the option, else from the SF_* environment variable.
		cfg.auth_method = SalesforceAuthMethod::kClientCredentials;
		cfg.client_id = OptionOrEnv(opts, context, "client_id", "SF_CLIENT_ID");
		cfg.client_secret = OptionOrEnv(opts, context, "client_secret", "SF_CLIENT_SECRET");
		cfg.login_url = OptionOrEnv(opts, context, "login_url", "SF_LOGIN_URL");
		ValidateLoginUrl(cfg.login_url);
		if (StringUtil::Contains(StringUtil::Lower(cfg.login_url), "login.salesforce.com") ||
		    StringUtil::Contains(StringUtil::Lower(cfg.login_url), "test.salesforce.com")) {
			throw BinderException("salesforce ATTACH (client_credentials): 'login_url' must be the org's My "
			                      "Domain URL (https://<domain>.my.salesforce.com); Salesforce rejects this "
			                      "flow on login.salesforce.com / test.salesforce.com.");
		}
	} else {
		throw BinderException("salesforce ATTACH: 'auth_source' must be 'options', 'env', "
		                      "'sfdx_url', 'jwt', 'sf_cli', or 'client_credentials' (got: '%s').",
		                      auth_source);
	}

	// --- api_version: from option or default, any auth_source --------------
	auto ver_it = opts.find("api_version");
	if (ver_it != opts.end() && !Trimmed(ver_it->second).empty()) {
		cfg.api_version = NormaliseApiVersion(ver_it->second);
	} else {
		cfg.api_version = kDefaultApiVersion;
	}

	// --- per-catalog scan overrides (P2.2 follow-up: no session leaks) ------
	auto qm = opts.find("query_mode");
	if (qm != opts.end() && !Trimmed(qm->second).empty()) {
		cfg.query_mode = StringUtil::Lower(Trimmed(qm->second));
		if (cfg.query_mode != "query" && cfg.query_mode != "queryall") {
			throw BinderException("salesforce ATTACH: query_mode must be 'query' or 'queryAll' (got '%s').",
			                      qm->second);
		}
		if (cfg.query_mode == "queryall") {
			cfg.query_mode = "queryAll";
		}
	}
	auto tp = opts.find("transport");
	if (tp != opts.end() && !Trimmed(tp->second).empty()) {
		cfg.transport = StringUtil::Lower(Trimmed(tp->second));
		if (cfg.transport != "rest" && cfg.transport != "bulk" && cfg.transport != "auto") {
			throw BinderException("salesforce ATTACH: transport must be 'rest', 'bulk' or 'auto' (got '%s').",
			                      tp->second);
		}
	}
	auto bc = opts.find("bulk_chunks");
	if (bc != opts.end() && !Trimmed(bc->second).empty()) {
		cfg.bulk_chunks = std::strtoll(Trimmed(bc->second).c_str(), nullptr, 10);
		if (cfg.bulk_chunks < 1 || cfg.bulk_chunks > 8) {
			throw BinderException("salesforce ATTACH: bulk_chunks must be between 1 and 8 (got '%s').", bc->second);
		}
	}

	return cfg;
}

} // namespace duckdb
