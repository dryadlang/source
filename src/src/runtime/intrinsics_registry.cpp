#include "dryad/runtime/intrinsics_registry.h"
#include "dryad/runtime/intrinsics.h"
#include "dryad/common/utils.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace dryad {

namespace {

bool path_contains_nul(const std::string& path) {
    return path.find('\0') != std::string::npos;
}

ssize_t write_all(int fd, const char* data, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        ssize_t n = ::write(fd, data + offset, size - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        offset += static_cast<size_t>(n);
    }
    return static_cast<ssize_t>(offset);
}

ssize_t read_up_to(int fd, char* data, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        ssize_t n = ::read(fd, data + offset, size - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return offset == 0 ? -1 : static_cast<ssize_t>(offset);
        }
        if (n == 0) {
            break;
        }
        offset += static_cast<size_t>(n);
    }
    return static_cast<ssize_t>(offset);
}

} // namespace

IntrinsicsRegistry& IntrinsicsRegistry::instance() {
    static IntrinsicsRegistry registry;
    return registry;
}

void IntrinsicsRegistry::register_intrinsic(const std::string& name, IntrinsicFunction func) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    // Registration is idempotent: every Interpreter construction calls
    // register_all(), including from worker threads. Re-registering must not
    // allocate new IDs, or compiled bytecode would drift away from the
    // registry and concurrent interpreters would corrupt the maps.
    auto existing = name_to_id_.find(name);
    if (existing != name_to_id_.end()) {
        intrinsics_[name] = std::move(func);
        functions_by_id_[existing->second] = intrinsics_[name];
        return;
    }

    const uint16_t id = next_id_++;
    intrinsics_[name] = func;
    functions_by_id_[id] = std::move(func);
    name_to_id_[name] = id;
}

Value IntrinsicsRegistry::call(const std::string& name, const std::vector<Value>& args) {
    IntrinsicFunction fn;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        auto it = intrinsics_.find(name);
        if (it == intrinsics_.end()) {
            throw DryadException("Unknown intrinsic: " + name);
        }
        fn = it->second;
    }
    return fn(args);
}

bool IntrinsicsRegistry::has(const std::string& name) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return intrinsics_.find(name) != intrinsics_.end();
}

Value IntrinsicsRegistry::call_by_id(uint16_t id, const std::vector<Value>& args) {
    IntrinsicFunction fn;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        auto it = functions_by_id_.find(id);
        if (it == functions_by_id_.end()) {
            throw DryadException("Unknown intrinsic ID: " + std::to_string(id));
        }
        fn = it->second;
    }
    return fn(args);
}

uint16_t IntrinsicsRegistry::get_id(const std::string& name) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = name_to_id_.find(name);
    if (it == name_to_id_.end()) {
        throw DryadException("Intrinsic not registered: " + name);
    }
    return it->second;
}

std::vector<std::pair<uint16_t, std::string>> IntrinsicsRegistry::list_all_intrinsics() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<std::pair<uint16_t, std::string>> result;
    result.reserve(name_to_id_.size());
    for (const auto& pair : name_to_id_) {
        result.emplace_back(pair.second, pair.first);
    }
    std::sort(result.begin(), result.end());
    return result;
}

void IntrinsicsRegistry::require_network_access() const {
    if (!network_allowed_) {
        throw DryadException(
            "Network access denied. Pass --allow-net to dryad or set DRYAD_ALLOW_NET=1");
    }
#ifndef _WIN32
    // A peer that hangs up must make a send fail with EPIPE, not end the whole
    // process with SIGPIPE: that would let any client stop a server. Only the
    // default disposition is replaced, so a handler the embedder installed stays.
    struct sigaction current {};
    if (::sigaction(SIGPIPE, nullptr, &current) == 0 && current.sa_handler == SIG_DFL) {
        ::signal(SIGPIPE, SIG_IGN);
    }
#endif
}

void IntrinsicsRegistry::register_file_io_intrinsics() {
    register_intrinsic("syscall.open", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2) {
            throw DryadException("syscall.open requires 2 arguments");
        }
        
        const std::string& path = args[0].as_string();
        int64_t flags = args[1].as_integer();
        if (path_contains_nul(path)) {
            return Value(static_cast<int64_t>(-1));
        }

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
        int fd = ::open(path.c_str(), static_cast<int>(flags) | O_CLOEXEC, 0644);
        return Value(static_cast<int64_t>(fd));
    });
    
    register_intrinsic("syscall.read", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2) {
            throw DryadException("syscall.read requires 2 arguments");
        }
        
        int64_t fd = args[0].as_integer();
        int64_t size = args[1].as_integer();
        
        if (size < 0) {
            return Value(static_cast<int64_t>(-1));
        }
        std::string buffer(static_cast<size_t>(size), '\0');
        ssize_t n = size == 0 ? 0 : read_up_to(static_cast<int>(fd), &buffer[0], static_cast<size_t>(size));

        if (n < 0) {
            return Value(static_cast<int64_t>(n));
        }

        buffer.resize(static_cast<size_t>(n));
        return Value(buffer);
    });
    
    register_intrinsic("syscall.write", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2) {
            throw DryadException("syscall.write requires 2 arguments");
        }
        
        int64_t fd = args[0].as_integer();
        const std::string& data = args[1].as_string();
        
        ssize_t n = write_all(static_cast<int>(fd), data.data(), data.size());
        return Value(static_cast<int64_t>(n));
    });
    
    register_intrinsic("syscall.close", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.close requires 1 argument");
        }
        
        int64_t fd = args[0].as_integer();
        int result = ::close(static_cast<int>(fd));
        return Value(static_cast<int64_t>(result));
    });

    register_intrinsic("syscall.read_buffer", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 4 || !args[0].is_integer() || !args[1].is_integer() ||
            !args[2].is_integer() || !args[3].is_integer()) {
            throw DryadException("syscall.read_buffer requires 4 integer arguments");
        }
        return MemoryManager::read_fd_to_buffer(
            args[0].as_integer(), args[1].as_integer(), args[2].as_integer(), args[3].as_integer());
    });

    register_intrinsic("syscall.write_buffer", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 4 || !args[0].is_integer() || !args[1].is_integer() ||
            !args[2].is_integer() || !args[3].is_integer()) {
            throw DryadException("syscall.write_buffer requires 4 integer arguments");
        }
        return MemoryManager::write_fd_from_buffer(
            args[0].as_integer(), args[1].as_integer(), args[2].as_integer(), args[3].as_integer());
    });

    register_intrinsic("syscall.fstat", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.fstat requires 1 integer argument");
        }
        struct stat st;
        if (::fstat(static_cast<int>(args[0].as_integer()), &st) < 0) {
            return Value(static_cast<int64_t>(-1));
        }
        return Value(static_cast<int64_t>(st.st_size));
    });

    register_intrinsic("syscall.fsync", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.fsync requires 1 integer argument");
        }
#ifdef _WIN32
        int result = ::_commit(static_cast<int>(args[0].as_integer()));
#else
        int result = ::fsync(static_cast<int>(args[0].as_integer()));
#endif
        return Value(static_cast<int64_t>(result));
    });
    
    register_intrinsic("syscall.unlink", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.unlink requires 1 argument");
        }
        
        const std::string& path = args[0].as_string();
        if (path_contains_nul(path)) {
            return Value(static_cast<int64_t>(-1));
        }
        int result = ::unlink(path.c_str());
        return Value(static_cast<int64_t>(result));
    });
    
    register_intrinsic("syscall.stat", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.stat requires 1 argument");
        }
        
        const std::string& path = args[0].as_string();
        if (path_contains_nul(path)) {
            return Value(static_cast<int64_t>(-1));
        }
        struct stat st;
        int result = ::stat(path.c_str(), &st);
        
        if (result < 0) {
            return Value(static_cast<int64_t>(result));
        }
        
        Value obj = Value::create_object();
        return obj;
    });
}

void IntrinsicsRegistry::register_time_intrinsics() {
    register_intrinsic("syscall.time", [](const std::vector<Value>& args) -> Value {
        (void)args;
        time_t now = ::time(nullptr);
        return Value(static_cast<int64_t>(now));
    });
    
    register_intrinsic("syscall.clock_gettime", [](const std::vector<Value>& args) -> Value {
        (void)args;
        struct timespec ts;
        ::clock_gettime(CLOCK_REALTIME, &ts);
        return Value(static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9);
    });
}

void IntrinsicsRegistry::register_memory_intrinsics() {
    register_intrinsic("syscall.malloc", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.malloc requires 1 argument");
        }
        
        int64_t size = args[0].as_integer();
        void* ptr = ::malloc(static_cast<size_t>(size));
        return Value(reinterpret_cast<int64_t>(ptr));
    });
    
    register_intrinsic("syscall.free", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.free requires 1 argument");
        }
        
        int64_t ptr_val = args[0].as_integer();
        ::free(reinterpret_cast<void*>(ptr_val));
        return Value();
    });
    
    register_intrinsic("syscall.realloc", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_integer()) {
            throw DryadException("syscall.realloc requires 2 integer arguments");
        }
        
        return MemoryManager::realloc(args[0].as_integer(), args[1].as_integer());
    });
    
    register_intrinsic("syscall.memcpy", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_integer() || 
            !args[1].is_integer() || !args[2].is_integer()) {
            throw DryadException("syscall.memcpy requires 3 integer arguments");
        }
        
        return MemoryManager::memcpy(args[0].as_integer(), args[1].as_integer(), args[2].as_integer());
    });
    
    register_intrinsic("syscall.memset", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_integer() || 
            !args[1].is_integer() || !args[2].is_integer()) {
            throw DryadException("syscall.memset requires 3 integer arguments");
        }
        
        return MemoryManager::memset(args[0].as_integer(), args[1].as_integer(), args[2].as_integer());
    });
    
    register_intrinsic("syscall.alloc_bytes", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.alloc_bytes requires 1 integer argument");
        }
        
        return MemoryManager::alloc_bytes(args[0].as_integer());
    });
    
    register_intrinsic("syscall.free_bytes", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.free_bytes requires 1 integer argument");
        }
        
        return MemoryManager::free_bytes(args[0].as_integer());
    });
    
    register_intrinsic("syscall.buffer_get", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_integer()) {
            throw DryadException("syscall.buffer_get requires 2 integer arguments");
        }
        
        return MemoryManager::buffer_get(args[0].as_integer(), args[1].as_integer());
    });
    
    register_intrinsic("syscall.buffer_set", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_integer() || 
            !args[1].is_integer() || !args[2].is_integer()) {
            throw DryadException("syscall.buffer_set requires 3 integer arguments");
        }
        
        return MemoryManager::buffer_set(args[0].as_integer(), args[1].as_integer(), args[2].as_integer());
    });
}

void IntrinsicsRegistry::register_string_intrinsics() {
    register_intrinsic("syscall.string_length", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_string()) {
            throw DryadException("syscall.string_length requires 1 string argument");
        }
        
        return Value(static_cast<int64_t>(args[0].as_string().size()));
    });

    register_intrinsic("syscall.int_to_string", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.int_to_string requires 1 integer argument");
        }
        return Value(std::to_string(args[0].as_integer()));
    });
    
    register_intrinsic("syscall.string_to_bytes", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_string() || 
            !args[1].is_integer() || !args[2].is_integer()) {
            throw DryadException("syscall.string_to_bytes requires 3 arguments (string, handle, offset)");
        }
        
        return MemoryManager::string_to_bytes(args[1].as_integer(), args[2].as_integer(), args[0].as_string());
    });
    
    register_intrinsic("syscall.bytes_to_string", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3 || !args[0].is_integer() || 
            !args[1].is_integer() || !args[2].is_integer()) {
            throw DryadException("syscall.bytes_to_string requires 3 integer arguments (handle, offset, count)");
        }
        
        return MemoryManager::bytes_to_string(args[0].as_integer(), args[1].as_integer(), args[2].as_integer());
    });

    register_intrinsic("syscall.string_starts_with", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_string() || !args[1].is_string()) {
            throw DryadException("syscall.string_starts_with requires 2 string arguments");
        }
        const std::string& value = args[0].as_string();
        const std::string& prefix = args[1].as_string();
        if (prefix.size() > value.size()) {
            return Value(false);
        }
        return Value(value.compare(0, prefix.size(), prefix) == 0);
    });
}

void IntrinsicsRegistry::register_misc_intrinsics() {
    register_intrinsic("runtime.get_stack_trace", [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value("[Stack trace placeholder - to be implemented with proper unwinding]");
    });
    
    register_intrinsic("runtime.create_object", [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value::create_object();
    });

    register_intrinsic("runtime.value_kind", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            return Value("null");
        }
        switch (args[0].type()) {
            case ValueType::Null: return Value("null");
            case ValueType::Boolean: return Value("boolean");
            case ValueType::Integer: return Value("integer");
            case ValueType::Float: return Value("float");
            case ValueType::String: return Value("string");
            case ValueType::Array: return Value("array");
            case ValueType::Object: return Value("object");
            case ValueType::Function: return Value("function");
            case ValueType::Class: return Value("class");
            case ValueType::Instance: return Value("instance");
            default: return Value("unknown");
        }
    });
    
    register_intrinsic("runtime.object_set", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 3) {
            throw DryadException("runtime.object_set requires 3 arguments (object, key, value)");
        }
        
        if (!args[0].is_object()) {
            throw DryadException("First argument must be an object");
        }
        if (!args[1].is_string()) {
            throw DryadException("Second argument (key) must be a string");
        }
        
        const_cast<Value&>(args[0]).object_set(args[1].as_string(), args[2]);
        return Value();
    });
    
    register_intrinsic("runtime.object_get", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2) {
            throw DryadException("runtime.object_get requires 2 arguments (object, key)");
        }
        
        if (!args[0].is_object()) {
            throw DryadException("First argument must be an object");
        }
        if (!args[1].is_string()) {
            throw DryadException("Second argument (key) must be a string");
        }
        
        return args[0].object_get(args[1].as_string());
    });
    
    register_intrinsic("runtime.array_length", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("runtime.array_length requires 1 argument (array)");
        }
        
        if (!args[0].is_array()) {
            throw DryadException("Argument must be an array");
        }
        
        return Value(static_cast<int64_t>(args[0].array_length()));
    });

    register_intrinsic("runtime.object_keys", [](const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_object()) {
            throw DryadException("runtime.object_keys requires 1 object argument");
        }
        Value result = Value::create_array();
        for (const auto& key : args[0].object_keys()) {
            result.array_push(Value(key));
        }
        return result;
    });

    register_intrinsic("runtime.array_push", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2 || !args[0].is_array()) {
            throw DryadException("runtime.array_push requires (array, value)");
        }
        const_cast<Value&>(args[0]).array_push(args[1]);
        return args[0];
    });
}

void IntrinsicsRegistry::register_all() {
    register_file_io_intrinsics();
    register_network_intrinsics();
    register_tls_intrinsics();
    register_filesystem_intrinsics();
    register_process_intrinsics();
    register_child_process_intrinsics();
    register_time_intrinsics();
    register_memory_intrinsics();
    register_string_intrinsics();
    register_misc_intrinsics();
    register_thread_intrinsics();
    register_event_loop_intrinsics();
    register_poller_intrinsics();

    // Appended last on purpose: intrinsic IDs are positional and are stored
    // in .dryadc companions. Inserting earlier would shift existing IDs.
    register_intrinsic("syscall.memmove", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 5) {
            throw DryadException("syscall.memmove requires 5 integer arguments");
        }
        for (size_t i = 0; i < 5; ++i) {
            if (!args[i].is_integer()) {
                throw DryadException("syscall.memmove requires 5 integer arguments");
            }
        }
        return MemoryManager::memmove(args[0].as_integer(), args[1].as_integer(),
                                      args[2].as_integer(), args[3].as_integer(),
                                      args[4].as_integer());
    });

    // Appended after memmove for the same reason: IDs are positional and are
    // stored in .dryadc companions.
    register_intrinsic("syscall.float_to_int", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 1 || !args[0].is_number()) {
            throw DryadException("syscall.float_to_int requires a number");
        }
        if (args[0].is_integer()) {
            return Value(args[0].as_integer());
        }
        const double value = args[0].as_float();
        if (!std::isfinite(value) || value >= 9223372036854775808.0 ||
            value < -9223372036854775808.0) {
            return Value();
        }
        return Value(static_cast<int64_t>(value));
    });

    register_intrinsic("syscall.int_to_float", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 1 || !args[0].is_integer()) {
            throw DryadException("syscall.int_to_float requires an integer");
        }
        return Value(static_cast<double>(args[0].as_integer()));
    });
}

} // namespace dryad