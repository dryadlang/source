#include "dryad/common/install_layout.h"

#include <cstdlib>
#include <system_error>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#endif

namespace fs = std::filesystem;

namespace dryad::install_layout {

fs::path executable_path() {
    std::error_code ec;
#if defined(__linux__)
    fs::path path = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : path;
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size);
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    fs::path path = fs::canonical(buffer.data(), ec);
    return ec ? fs::path{} : path;
#else
    return {};
#endif
}

std::string resolve_stdlib_root(const char* env,
                                const fs::path& exe,
                                const std::string& fallback) {
    if (env != nullptr && env[0] != '\0') {
        return env;
    }
    if (!exe.empty()) {
        std::error_code ec;
        const fs::path installed =
            exe.parent_path().parent_path() / "share" / "dryad" / "stdlib";
        if (fs::is_directory(installed, ec)) {
            return installed.string();
        }
    }
    return fallback;
}

std::string stdlib_root(const std::string& fallback) {
    return resolve_stdlib_root(std::getenv("DRYAD_STDLIB_DIR"), executable_path(), fallback);
}

} // namespace dryad::install_layout
