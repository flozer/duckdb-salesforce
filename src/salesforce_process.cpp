// Minimal child-process runner for auth_source 'sf_cli'.
//
// Security invariants (SECURITY.md):
//  - fixed argv, no shell: arguments are never parsed by a command interpreter;
//  - stdin is /dev/null, so the child can never block waiting for input;
//  - the captured stdout may contain credentials and NEVER appears in an error.

// The POSIX system headers must come before any DuckDB header: on macOS,
// DuckDB v2.0's duckdb/common/helper.hpp redefines __restrict as __restrict__,
// which turns the SDK's <spawn.h> prototypes (char *const __argv[__restrict])
// into invalid C++ if <spawn.h> is parsed afterwards.
#ifndef _WIN32
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char **environ;
#endif

#include "salesforce_process.hpp"

#include "duckdb/common/exception.hpp"

namespace duckdb {

#ifdef _WIN32

ProcessResult RunProcess(const vector<string> &argv, int, size_t) {
	throw NotImplementedException("salesforce: running '%s' is not supported on Windows yet.",
	                              argv.empty() ? "" : argv[0]);
}

#else

ProcessResult RunProcess(const vector<string> &argv, int timeout_seconds, size_t max_output) {
	D_ASSERT(!argv.empty());
	const string &prog = argv[0];

	vector<char *> cargv;
	for (const auto &a : argv) {
		cargv.push_back(const_cast<char *>(a.c_str()));
	}
	cargv.push_back(nullptr);

	// Close-on-exec on both ends (dup2 below clears it on the child's stdout copy).
	// pipe2 sets it atomically, so a process spawned by another thread can't
	// inherit the write end and delay EOF; macOS has no pipe2. Other fds rely on
	// close-on-exec as well, as in libuv, Rust and Go.
	int fds[2];
#ifdef __linux__
	int prc = pipe2(fds, O_CLOEXEC);
#else
	int prc = pipe(fds);
#endif
	if (prc != 0) {
		throw IOException("salesforce: could not create a pipe to run '%s' (%s).", prog, strerror(errno));
	}
	// Each setup step runs only if all before it succeeded; the first error
	// number lands in rc and takes the spawn-failure path below.
	int rc = 0;
#ifndef __linux__
	if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) == -1 || fcntl(fds[1], F_SETFD, FD_CLOEXEC) == -1) {
		rc = errno;
	}
#endif

	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	bool have_actions = false;
	bool have_attr = false;
	if (rc == 0) {
		rc = posix_spawn_file_actions_init(&actions);
		have_actions = rc == 0;
	}
	if (rc == 0) {
		rc = posix_spawnattr_init(&attr);
		have_attr = rc == 0;
	}
	if (rc == 0) {
		rc = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
	}
	if (rc == 0) {
		rc = posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
	}
	if (rc == 0) {
		rc = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	}
	// Own process group, so a timeout kills the child and anything it started.
	if (rc == 0) {
		rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
	}
	if (rc == 0) {
		rc = posix_spawnattr_setpgroup(&attr, 0);
	}

	pid_t pid = -1;
	if (rc == 0) {
		rc = posix_spawnp(&pid, prog.c_str(), &actions, &attr, cargv.data(), environ);
	}
	if (have_actions) {
		posix_spawn_file_actions_destroy(&actions);
	}
	if (have_attr) {
		posix_spawnattr_destroy(&attr);
	}
	close(fds[1]);
	if (rc != 0) {
		close(fds[0]);
		if (rc == ENOENT) {
			throw IOException("salesforce: '%s' was not found on PATH.", prog);
		}
		throw IOException("salesforce: could not start '%s' (%s).", prog, strerror(rc));
	}

	auto kill_and_reap = [&]() {
		kill(-pid, SIGKILL);
		if (fds[0] >= 0) {
			close(fds[0]);
		}
		while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
		}
	};

	ProcessResult result;
	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);
	char buf[4096];
	while (true) {
		auto remaining =
		    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
		if (remaining <= 0) {
			kill_and_reap();
			throw IOException("salesforce: '%s' did not finish within %d seconds.", prog, timeout_seconds);
		}
		struct pollfd p = {fds[0], POLLIN, 0};
		int pr = poll(&p, 1, static_cast<int>(remaining));
		if (pr == 0) {
			continue; // timed out: caught by the deadline check at the top
		}
		// If poll failed, skip the read (it could block past the deadline) and
		// handle poll's errno below like a read error.
		ssize_t n = pr > 0 ? read(fds[0], buf, sizeof(buf)) : -1;
		if (n < 0) {
			if (errno == EINTR) {
				continue; // interrupted by a signal: retry
			}
			int err = errno; // kill_and_reap may overwrite errno
			kill_and_reap();
			throw IOException("salesforce: failed reading output of '%s' (%s).", prog, strerror(err));
		}
		if (n == 0) {
			break; // EOF: the child closed stdout (normally because it exited)
		}
		result.stdout_data.append(buf, static_cast<size_t>(n));
		if (result.stdout_data.size() > max_output) {
			kill_and_reap();
			throw IOException("salesforce: output of '%s' exceeded %llu bytes.", prog,
			                  static_cast<unsigned long long>(max_output));
		}
	}
	close(fds[0]);
	fds[0] = -1; // already closed: kill_and_reap must not close it again

	// Wait for the exit status in case the child closed stdout without exiting.
	int status = 0;
	while (true) {
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			break;
		}
		if (w < 0 && errno != EINTR) {
			// If exit status is unavailable because e.g. the host program ignores SIGCHLD
			// and reaps the child processes, exit_code stays -1, which callers treat as a failure.
			return result;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			kill_and_reap();
			throw IOException("salesforce: '%s' did not finish within %d seconds.", prog, timeout_seconds);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	if (WIFEXITED(status)) {
		result.exit_code = WEXITSTATUS(status);
		// Exit 127 with no output means "command not found": older glibc reports a
		// missing program this way instead of ENOENT, and so does a script whose
		// interpreter (node, for sf) is missing.
		if (result.exit_code == 127 && result.stdout_data.empty()) {
			throw IOException("salesforce: '%s' or a program it needs (such as node) was not found on PATH.", prog);
		}
	} else if (WIFSIGNALED(status)) {
		throw IOException("salesforce: '%s' was terminated by signal %d.", prog, WTERMSIG(status));
	}
	return result;
}

#endif

} // namespace duckdb
