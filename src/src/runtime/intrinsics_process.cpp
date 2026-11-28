#include "dryad/runtime/intrinsics_registry.h"
#include "dryad/common/utils.h"
#include <unistd.h>
#include <cstdlib>
#include <mutex>
#include <shared_mutex>

extern char** environ;

namespace dryad {

void IntrinsicsRegistry::set_script_arguments(const std::string& script_path,
                                              const std::vector<std::string>& arguments) {
    std::unique_lock lock(mutex_);
    script_path_ = script_path;
    script_arguments_ = arguments;
}

std::string IntrinsicsRegistry::script_path() const {
    std::shared_lock lock(mutex_);
    return script_path_;
}

std::vector<std::string> IntrinsicsRegistry::script_arguments() const {
    std::shared_lock lock(mutex_);
    return script_arguments_;
}

namespace {

// A name the environment functions accept: a non-empty string without '='
// or NUL. The Dryad side validates first; this keeps the C calls safe.
const std::string& env_name(const std::vector<Value>& args, const char* intrinsic) {
    if (args.empty() || !args[0].is_string()) {
        throw DryadException(std::string(intrinsic) + " requires a string name");
    }
    const std::string& name = args[0].as_string();
    if (name.empty() || name.find('=') != std::string::npos || name.find('\0') != std::string::npos) {
        throw DryadException(std::string(intrinsic) + ": invalid environment variable name");
    }
    return name;
}

} // namespace

void IntrinsicsRegistry::register_process_intrinsics() {
    register_intrinsic("syscall.getpid", [](const std::vector<Value>& args) -> Value {
        (void)args;
        pid_t pid = ::getpid();
        return Value(static_cast<int64_t>(pid));
    });
    
    register_intrinsic("syscall.getenv", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.getenv requires 1 argument");
        }
        
        const std::string& name = args[0].as_string();
        const char* value = ::getenv(name.c_str());
        
        if (value != nullptr) {
            return Value(std::string(value));
        }
        return Value("");
    });
    
    register_intrinsic("syscall.setenv", [](const std::vector<Value>& args) -> Value {
        if (args.size() < 2) {
            throw DryadException("syscall.setenv requires 2 arguments");
        }
        
        const std::string& name = args[0].as_string();
        const std::string& value = args[1].as_string();
        
#ifdef _WIN32
        int result = ::_putenv_s(name.c_str(), value.c_str());
#else
        int result = ::setenv(name.c_str(), value.c_str(), 1);
#endif
        return Value(static_cast<int64_t>(result));
    });
    
    register_intrinsic("syscall.unsetenv", [](const std::vector<Value>& args) -> Value {
        const std::string& name = env_name(args, "syscall.unsetenv");
        return Value(static_cast<int64_t>(::unsetenv(name.c_str())));
    });

    // Whether a variable is set (getenv cannot tell unset from empty).
    register_intrinsic("syscall.hasenv", [](const std::vector<Value>& args) -> Value {
        const std::string& name = env_name(args, "syscall.hasenv");
        return Value(::getenv(name.c_str()) != nullptr);
    });

    // Every "NAME=value" entry of the environment.
    register_intrinsic("syscall.environ", [](const std::vector<Value>& args) -> Value {
        (void)args;
        Value entries = Value::create_array();
        for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
            entries.array_push(Value(std::string(*entry)));
        }
        return entries;
    });

    register_intrinsic("syscall.script_path", [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value(IntrinsicsRegistry::instance().script_path());
    });

    register_intrinsic("syscall.script_arguments", [](const std::vector<Value>& args) -> Value {
        (void)args;
        Value list = Value::create_array();
        for (const std::string& argument : IntrinsicsRegistry::instance().script_arguments()) {
            list.array_push(Value(argument));
        }
        return list;
    });

    register_intrinsic("syscall.sleep", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            throw DryadException("syscall.sleep requires 1 argument");
        }
        
        int64_t seconds = args[0].as_integer();
        unsigned int result = ::sleep(static_cast<unsigned int>(seconds));
        return Value(static_cast<int64_t>(result));
    });
    
    register_intrinsic("syscall.exit", [](const std::vector<Value>& args) -> Value {
        int64_t code = 0;
        if (!args.empty()) {
            code = args[0].as_integer();
        }
        ::exit(static_cast<int>(code));
        return Value();
    });
}

} // namespace dryad