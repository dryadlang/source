// Where an installed Dryad keeps its files, relative to the `dryad` binary.
//
//   <prefix>/bin/dryad
//   <prefix>/share/dryad/stdlib/...
//
// The layout is what lets an installation be moved, or several versions live
// side by side, without the binary remembering where it was built.

#pragma once

#include <filesystem>
#include <string>

namespace dryad::install_layout {

// Absolute path of the running executable, or empty when the platform cannot
// say (the caller then falls back to the compiled-in location).
std::filesystem::path executable_path();

// The standard library directory, in order of preference:
//   1. `env` (the DRYAD_STDLIB_DIR variable) when set and not empty;
//   2. `<exe>/../share/dryad/stdlib` when that directory exists;
//   3. `fallback` (where the build tree keeps it).
std::string resolve_stdlib_root(const char* env,
                                const std::filesystem::path& exe,
                                const std::string& fallback);

// resolve_stdlib_root for the running process.
std::string stdlib_root(const std::string& fallback);

} // namespace dryad::install_layout
