// @std/process pieces that need the host: arguments set the way the dryad
// CLI sets them, and Process_Exit ending a real (child) process with its
// status. The rest of the package is tested in tests/stdlib/process/.

#include <gtest/gtest.h>
#include "dryad/compiler/interpreter.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace dryad;

namespace {

std::string run(const std::string& source, ExecutionMode mode) {
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto program = parser.parse();
    Interpreter interpreter;
    interpreter.set_stdlib_root(DRYAD_STDLIB_DIR);
    if (mode == ExecutionMode::Bytecode) {
        interpreter.set_default_execution_mode(ExecutionMode::Bytecode);
    }
    testing::internal::CaptureStdout();
    try {
        interpreter.execute(program.get());
    } catch (const std::exception& ex) {
        return testing::internal::GetCapturedStdout() + "error: " + ex.what() + "\n";
    }
    return testing::internal::GetCapturedStdout();
}

// Runs `source` in a forked child and returns its exit status, or -1 when it
// did not exit normally.
int exit_status_of(const std::string& source) {
    const pid_t pid = ::fork();
    if (pid == 0) {
        run(source, ExecutionMode::Interpreter);
        ::_exit(99);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (!WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}

} // namespace

TEST(ProcessTest, ArgumentsAndScriptPathComeFromTheHost) {
    Interpreter host;
    host.set_script_arguments("app.dryad", {"one", "two words", "--flag"});
    const std::string source = R"(
        import { Process_Arguments, Process_ScriptPath } from "@std/process";
        let args = Process_Arguments();
        print(Process_ScriptPath());
        print(__runtime_array_length(args));
        print(args[0] + "|" + args[1] + "|" + args[2]);
    )";
    const std::string expected = "app.dryad\n3\none|two words|--flag\n";
    EXPECT_EQ(run(source, ExecutionMode::Interpreter), expected);
    EXPECT_EQ(run(source, ExecutionMode::Bytecode), expected);
    host.set_script_arguments("", {});
}

TEST(ProcessTest, ExitEndsTheProcessWithItsStatus) {
    EXPECT_EQ(exit_status_of(R"(
        import { Process_Exit } from "@std/process";
        Process_Exit(7);
    )"), 7);
    EXPECT_EQ(exit_status_of(R"(
        import { Process_Exit } from "@std/process";
        Process_Exit();
    )"), 0);
    // An invalid code returns an error instead of exiting.
    EXPECT_EQ(exit_status_of(R"(
        import { Process_Exit } from "@std/process";
        Process_Exit(300);
    )"), 99);
}

TEST(ProcessTest, ChildProcessesRunInBothTiers) {
    const std::string source = R"(
        import { Process_Run } from "@std/process";
        let r = Process_Run(["sh", "-c", "cat; echo done >&2; exit 4"], "piped in");
        print(r[0].stdout + "|" + r[0].stderr + "|" + __int_to_string(r[0].exitCode));
    )";
    const std::string expected = "piped in|done\n|4\n";
    EXPECT_EQ(run(source, ExecutionMode::Interpreter), expected);
    EXPECT_EQ(run(source, ExecutionMode::Bytecode), expected);
}

TEST(ProcessTest, EnvironmentIsSharedWithTheHost) {
    ::setenv("DRYAD_PROCESS_HOST_VAR", "from host", 1);
    const std::string source = R"(
        import { Process_GetEnv, Process_SetEnv } from "@std/process";
        print(Process_GetEnv("DRYAD_PROCESS_HOST_VAR")[0]);
        Process_SetEnv("DRYAD_PROCESS_HOST_VAR", "from dryad");
    )";
    EXPECT_EQ(run(source, ExecutionMode::Interpreter), "from host\n");
    const char* value = ::getenv("DRYAD_PROCESS_HOST_VAR");
    ASSERT_NE(value, nullptr);
    EXPECT_STREQ(value, "from dryad");
    ::unsetenv("DRYAD_PROCESS_HOST_VAR");
}
