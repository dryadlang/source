#include "dryad/common/install_layout.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using dryad::install_layout::executable_path;
using dryad::install_layout::resolve_stdlib_root;

namespace {

class InstallLayoutTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() / ("dryad-layout-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                                             ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root_);
        fs::create_directories(root_ / "bin");
    }
    void TearDown() override { fs::remove_all(root_); }

    // Creates <root>/share/dryad/stdlib and returns the fake binary path.
    fs::path with_stdlib() {
        fs::create_directories(root_ / "share" / "dryad" / "stdlib");
        return root_ / "bin" / "dryad";
    }

    fs::path root_;
};

TEST_F(InstallLayoutTest, EnvironmentWinsOverTheInstalledLayout) {
    const fs::path exe = with_stdlib();
    EXPECT_EQ(resolve_stdlib_root("/custom/std", exe, "fallback"), "/custom/std");
}

TEST_F(InstallLayoutTest, StdlibNextToTheBinaryIsUsedWhenNothingIsSet) {
    const fs::path exe = with_stdlib();
    EXPECT_EQ(resolve_stdlib_root(nullptr, exe, "fallback"), (root_ / "share" / "dryad" / "stdlib").string());
    // An empty variable counts as unset.
    EXPECT_EQ(resolve_stdlib_root("", exe, "fallback"), (root_ / "share" / "dryad" / "stdlib").string());
}

TEST_F(InstallLayoutTest, FallsBackWhenThereIsNoInstalledStdlib) {
    EXPECT_EQ(resolve_stdlib_root(nullptr, root_ / "bin" / "dryad", "fallback"), "fallback");
    EXPECT_EQ(resolve_stdlib_root(nullptr, fs::path{}, "fallback"), "fallback");
}

TEST_F(InstallLayoutTest, AFileIsNotAStdlibDirectory) {
    fs::create_directories(root_ / "share" / "dryad");
    std::ofstream(root_ / "share" / "dryad" / "stdlib") << "not a directory";
    EXPECT_EQ(resolve_stdlib_root(nullptr, root_ / "bin" / "dryad", "fallback"), "fallback");
}

TEST_F(InstallLayoutTest, TheRunningExecutableIsAnAbsoluteExistingPath) {
#if defined(__linux__) || defined(__APPLE__)
    const fs::path exe = executable_path();
    EXPECT_TRUE(exe.is_absolute()) << exe;
    EXPECT_TRUE(fs::exists(exe)) << exe;
#else
    EXPECT_TRUE(executable_path().empty());
#endif
}

} // namespace
