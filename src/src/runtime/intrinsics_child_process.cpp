// Child processes for @std/process: start one with posix_spawn, move bytes
// through its pipes without blocking, wait for it, signal it. Each intrinsic
// is one system call (plus setup); the protocol logic lives in Dryad.

#include "dryad/runtime/intrinsics_registry.h"
#include "dryad/common/utils.h"
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace dryad {

namespace {

// How a child's standard stream is connected.
enum class StreamMode { Inherit = 0, Pipe = 1, Null = 2 };

std::string errno_text(const char* what, int error) {
    return std::string(what) + ": " + std::strerror(error);
}

// A pipe whose ends are closed on exec. pipe2 is atomic but Linux-only (and
// the BSDs); elsewhere the flag is set right after, which is enough here since
// children are started with posix_spawn and only the intended ends are dup'ed.
bool make_cloexec_pipe(int fds[2]) {
#if defined(__linux__)
    return ::pipe2(fds, O_CLOEXEC) == 0;
#else
    if (::pipe(fds) != 0) {
        return false;
    }
    for (int index = 0; index < 2; ++index) {
        if (::fcntl(fds[index], F_SETFD, FD_CLOEXEC) != 0) {
            const int saved = errno;
            ::close(fds[0]);
            ::close(fds[1]);
            errno = saved;
            return false;
        }
    }
    return true;
#endif
}

// Strings of a Dryad array, checked: no NUL, since they become C strings.
std::vector<std::string> string_list(const Value& value, const char* what) {
    if (!value.is_array()) {
        throw DryadException(std::string("syscall.spawn: ") + what + " must be an array");
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < value.array_length(); ++i) {
        const Value item = value.array_get(i);
        if (!item.is_string() || item.as_string().find('\0') != std::string::npos) {
            throw DryadException(std::string("syscall.spawn: ") + what + " entries must be strings without NUL");
        }
        out.push_back(item.as_string());
    }
    return out;
}

std::vector<char*> c_strings(std::vector<std::string>& items) {
    std::vector<char*> out;
    for (auto& item : items) {
        out.push_back(item.data());
    }
    out.push_back(nullptr);
    return out;
}

StreamMode stream_mode(const Value& value) {
    if (!value.is_integer() || value.as_integer() < 0 || value.as_integer() > 2) {
        throw DryadException("syscall.spawn: stream modes are 0 (inherit), 1 (pipe) or 2 (null)");
    }
    return static_cast<StreamMode>(value.as_integer());
}

// Writes to a pipe whose reader went away fail with EPIPE instead of killing
// the process. Children get SIGPIPE back through POSIX_SPAWN_SETSIGDEF.
void ignore_sigpipe_once() {
    static std::once_flag once;
    std::call_once(once, [] { ::signal(SIGPIPE, SIG_IGN); });
}

// Owns the file descriptors and posix_spawn objects of one spawn attempt, so
// every exit path releases them.
class SpawnSetup {
public:
    SpawnSetup() {
        ::posix_spawn_file_actions_init(&actions_);
        ::posix_spawnattr_init(&attributes_);
    }

    ~SpawnSetup() {
        ::posix_spawn_file_actions_destroy(&actions_);
        ::posix_spawnattr_destroy(&attributes_);
        for (int fd : child_ends_) {
            ::close(fd);
        }
        for (int& fd : parent_ends_) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    }

    SpawnSetup(const SpawnSetup&) = delete;
    SpawnSetup& operator=(const SpawnSetup&) = delete;

    // Connects child descriptor `target` (0, 1, 2). Returns "" or an error.
    std::string connect(int target, StreamMode mode) {
        if (mode == StreamMode::Inherit) {
            return "";
        }
        if (mode == StreamMode::Null) {
            const int flags = target == 0 ? O_RDONLY : O_WRONLY;
            ::posix_spawn_file_actions_addopen(&actions_, target, "/dev/null", flags, 0);
            return "";
        }
        int fds[2];
        if (!make_cloexec_pipe(fds)) {
            return errno_text("pipe", errno);
        }
        // fds[0] reads, fds[1] writes. The child gets the end it uses.
        const int child_end = target == 0 ? fds[0] : fds[1];
        const int parent_end = target == 0 ? fds[1] : fds[0];
        child_ends_.push_back(child_end);
        parent_ends_[target] = parent_end;
        ::posix_spawn_file_actions_adddup2(&actions_, child_end, target);
        return "";
    }

    // Returns "" or an error.
    std::string change_directory(const std::string& cwd) {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29))
        const int rc = ::posix_spawn_file_actions_addchdir_np(&actions_, cwd.c_str());
        return rc == 0 ? "" : errno_text("chdir", rc);
#else
        (void)cwd;
        return "Setting the working directory of a child process is not supported on this platform";
#endif
    }

    void restore_default_signals() {
        sigset_t defaults;
        sigemptyset(&defaults);
        sigaddset(&defaults, SIGPIPE);
        ::posix_spawnattr_setsigdefault(&attributes_, &defaults);
        ::posix_spawnattr_setflags(&attributes_, POSIX_SPAWN_SETSIGDEF);
    }

    // Starts the child. Returns [pid, stdin, stdout, stderr] (-1 for streams
    // that are not pipes), or an error string.
    Value spawn(std::vector<std::string>& argv, std::vector<std::string>* env) {
        std::vector<char*> c_argv = c_strings(argv);
        std::vector<char*> c_env;
        char** envp = environ;
        if (env != nullptr) {
            c_env = c_strings(*env);
            envp = c_env.data();
        }
        pid_t pid = 0;
        // posix_spawnp searches PATH unless the program name has a slash.
        const int rc = ::posix_spawnp(&pid, c_argv[0], &actions_, &attributes_, c_argv.data(), envp);
        if (rc != 0) {
            return Value(errno_text(argv[0].c_str(), rc));
        }
        Value result = Value::create_array();
        result.array_push(Value(static_cast<int64_t>(pid)));
        for (int& fd : parent_ends_) {
            result.array_push(Value(static_cast<int64_t>(fd)));
            fd = -1;  // ownership passes to the caller
        }
        return result;
    }

private:
    posix_spawn_file_actions_t actions_;
    posix_spawnattr_t attributes_;
    std::vector<int> child_ends_;
    int parent_ends_[3] = {-1, -1, -1};
};

} // namespace

void IntrinsicsRegistry::register_child_process_intrinsics() {
    // spawn(argv, env | null, cwd | null, stdinMode, stdoutMode, stderrMode)
    // -> [pid, stdinFd, stdoutFd, stderrFd] or an error string. Parent pipe
    // ends are non-blocking and close-on-exec.
    register_intrinsic("syscall.spawn", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 6) {
            throw DryadException("syscall.spawn requires 6 arguments");
        }
        std::vector<std::string> argv = string_list(args[0], "argv");
        if (argv.empty()) {
            throw DryadException("syscall.spawn: argv must not be empty");
        }
        std::vector<std::string> env;
        const bool replace_env = !args[1].is_null();
        if (replace_env) {
            env = string_list(args[1], "env");
        }
        ignore_sigpipe_once();

        SpawnSetup setup;
        setup.restore_default_signals();
        for (int target = 0; target < 3; ++target) {
            const std::string err = setup.connect(target, stream_mode(args[3 + static_cast<size_t>(target)]));
            if (!err.empty()) {
                return Value(err);
            }
        }
        if (!args[2].is_null()) {
            if (!args[2].is_string() || args[2].as_string().find('\0') != std::string::npos) {
                throw DryadException("syscall.spawn: cwd must be a string without NUL");
            }
            const std::string err = setup.change_directory(args[2].as_string());
            if (!err.empty()) {
                return Value(err);
            }
        }
        Value result = setup.spawn(argv, replace_env ? &env : nullptr);
        if (result.is_array()) {
            for (size_t i = 1; i < 4; ++i) {
                const int fd = static_cast<int>(result.array_get(i).as_integer());
                if (fd >= 0) {
                    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
                }
            }
        }
        return result;
    });

    // pipe_read(fd, max) -> bytes read ("" at end of file), null when no data
    // is available yet, or -1 on error.
    register_intrinsic("syscall.pipe_read", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_integer() || args[1].as_integer() <= 0) {
            throw DryadException("syscall.pipe_read requires fd and a positive size");
        }
        std::string buffer(static_cast<size_t>(args[1].as_integer()), '\0');
        while (true) {
            const ssize_t n = ::read(static_cast<int>(args[0].as_integer()), buffer.data(), buffer.size());
            if (n >= 0) {
                buffer.resize(static_cast<size_t>(n));
                return Value(buffer);
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return Value();
            }
            return Value(static_cast<int64_t>(-1));
        }
    });

    // pipe_write(fd, data, offset) -> bytes of data[offset..] written (0 when
    // the pipe is full), or -1 on error (EPIPE: the reader is gone).
    register_intrinsic("syscall.pipe_write", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_integer() || !args[1].is_string() || !args[2].is_integer()) {
            throw DryadException("syscall.pipe_write requires fd, data and offset");
        }
        const std::string& data = args[1].as_string();
        const int64_t offset = args[2].as_integer();
        if (offset < 0 || static_cast<size_t>(offset) > data.size()) {
            throw DryadException("syscall.pipe_write: offset out of range");
        }
        while (true) {
            const ssize_t n = ::write(static_cast<int>(args[0].as_integer()), data.data() + offset,
                                      data.size() - static_cast<size_t>(offset));
            if (n >= 0) {
                return Value(static_cast<int64_t>(n));
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return Value(static_cast<int64_t>(0));
            }
            return Value(static_cast<int64_t>(-1));
        }
    });

    // poll(fds, events, timeoutMs) -> the revents of each fd, or -1 on error.
    // Event bits: 1 readable, 4 writable, 8 error, 16 hang-up, 32 invalid.
    register_intrinsic("syscall.poll", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_array() || !args[1].is_array() || !args[2].is_integer() ||
            args[0].array_length() != args[1].array_length()) {
            throw DryadException("syscall.poll requires fds, events (same length) and a timeout");
        }
        std::vector<pollfd> fds(args[0].array_length());
        for (size_t i = 0; i < fds.size(); ++i) {
            fds[i].fd = static_cast<int>(args[0].array_get(i).as_integer());
            fds[i].events = static_cast<short>(args[1].array_get(i).as_integer());
            fds[i].revents = 0;
        }
        int rc = 0;
        do {
            rc = ::poll(fds.data(), fds.size(), static_cast<int>(args[2].as_integer()));
        } while (rc < 0 && errno == EINTR);
        if (rc < 0) {
            return Value(static_cast<int64_t>(-1));
        }
        Value revents = Value::create_array();
        for (const pollfd& entry : fds) {
            revents.array_push(Value(static_cast<int64_t>(entry.revents)));
        }
        return revents;
    });

    // waitpid(pid, block) -> [finished, exitCode | null, signal | null], or an
    // error string. With block false, [false, null, null] while it runs.
    register_intrinsic("syscall.waitpid", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_boolean()) {
            throw DryadException("syscall.waitpid requires pid and block");
        }
        int status = 0;
        pid_t rc = 0;
        do {
            rc = ::waitpid(static_cast<pid_t>(args[0].as_integer()), &status, args[1].as_boolean() ? 0 : WNOHANG);
        } while (rc < 0 && errno == EINTR);
        if (rc < 0) {
            return Value(errno_text("waitpid", errno));
        }
        Value result = Value::create_array();
        if (rc == 0) {
            result.array_push(Value(false));
            result.array_push(Value());
            result.array_push(Value());
            return result;
        }
        result.array_push(Value(true));
        if (WIFEXITED(status)) {
            result.array_push(Value(static_cast<int64_t>(WEXITSTATUS(status))));
            result.array_push(Value());
        } else {
            result.array_push(Value());
            result.array_push(Value(static_cast<int64_t>(WTERMSIG(status))));
        }
        return result;
    });

    // kill(pid, signal) -> 0, or -1 on error.
    register_intrinsic("syscall.kill", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_integer() || args[0].as_integer() <= 0) {
            throw DryadException("syscall.kill requires a positive pid and a signal");
        }
        return Value(static_cast<int64_t>(
            ::kill(static_cast<pid_t>(args[0].as_integer()), static_cast<int>(args[1].as_integer()))));
    });
}

} // namespace dryad
