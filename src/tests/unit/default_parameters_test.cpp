// Default parameter values in both execution tiers. The interpreter evaluates
// a default when an argument is missing. The bytecode VM routes such calls to
// the interpreter (CALL_GLOBAL) and keeps full-arity calls on CALL. Each
// script prints its results, and both tiers must print the same thing.

#include <gtest/gtest.h>
#include "dryad/compiler/bytecode_compiler.h"
#include "dryad/compiler/interpreter.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include "dryad/runtime/opcode.h"
#include <algorithm>
#include <string>
#include <vector>

using namespace dryad;

namespace {

std::unique_ptr<Program> parse(const std::string& source) {
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    return parser.parse();
}

std::string run(const std::string& source, ExecutionMode mode) {
    auto program = parse(source);
    Interpreter interpreter;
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

void expect_both(const std::string& source, const std::string& expected) {
    EXPECT_EQ(run(source, ExecutionMode::Interpreter), expected) << "interpreter\n" << source;
    EXPECT_EQ(run(source, ExecutionMode::Bytecode), expected) << "bytecode VM\n" << source;
}

// Opcodes of a function, walked instruction by instruction.
std::vector<Opcode> opcodes_of(const CompiledFunction& function) {
    std::vector<Opcode> ops;
    const auto& code = function.module.code;
    size_t pc = 0;
    while (pc < code.size()) {
        const auto op = static_cast<Opcode>(code[pc]);
        ops.push_back(op);
        pc += opcode_size(op);
    }
    return ops;
}

bool has(const std::vector<Opcode>& ops, Opcode op) {
    return std::find(ops.begin(), ops.end(), op) != ops.end();
}

} // namespace

TEST(DefaultParametersTest, MissingArgumentsTakeTheirDefaults) {
    expect_both(R"(
        function f(a, b = 2, c = 10) { return a + b + c; }
        print(f(1));
        print(f(1, 5));
        print(f(1, 5, 7));
    )", "13\n16\n13\n");
}

TEST(DefaultParametersTest, WorksFromInsideAFunctionWithLocals) {
    expect_both(R"(
        function f(a, b = 2) { let c = 10; return a + b + c; }
        function main() { let x = 100; return f(1) + x; }
        print(main());
    )", "113\n");
}

TEST(DefaultParametersTest, AnExplicitNullIsNotReplaced) {
    expect_both(R"(
        function f(a, b = 2) { return b; }
        print(f(1, null));
    )", "null\n");
}

TEST(DefaultParametersTest, DefaultsAreEvaluatedAtEachCall) {
    expect_both(R"(
        let counter = 0;
        function next() { counter = counter + 1; return counter; }
        function f(a = next()) { return a; }
        print(f());
        print(f());
        print(f(40));
        print(counter);
    )", "1\n2\n40\n2\n");
}

TEST(DefaultParametersTest, RecursionAndFunctionValues) {
    expect_both(R"(
        function sum(n, acc = 0) {
            if (n == 0) { return acc; }
            return sum(n - 1, acc + n);
        }
        function twice(x, factor = 2) { return x * factor; }
        let table = { "twice": twice };
        let g = table["twice"];
        print(sum(10));
        print(g(21));
        print(g(7, 3));
    )", "55\n42\n21\n");
}

TEST(DefaultParametersTest, LambdasWithDefaults) {
    expect_both(R"(
        let add = function(a, b = 3) { return a + b; };
        print(add(1));
        print(add(1, 1));
    )", "4\n2\n");
}

TEST(DefaultParametersTest, ArityErrorsMatchTheInterpreter) {
    expect_both(R"(
        function f(a, b = 2) { return a + b; }
        print(f());
    )", "error: Function expects between 1 and 2 arguments, got 0\n");
    expect_both(R"(
        function f(a, b = 2) { return a + b; }
        print(f(1, 2, 3));
    )", "error: Function expects between 1 and 2 arguments, got 3\n");
    expect_both(R"(
        function g(a, b) { return a + b; }
        print(g(1));
    )", "error: Function expects between 2 and 2 arguments, got 1\n");
}

TEST(DefaultParametersTest, FullArityCallsStayOnTheFastPath) {
    const std::string source = R"(
        function f(a, b = 2) { return a + b; }
        function full() { return f(1, 2); }
        function short_call() { return f(1); }
    )";
    auto program = parse(source);
    Interpreter interp;
    interp.execute(program.get());
    BytecodeCompiler compiler;
    const CompiledProgram compiled = compiler.compile_program(program.get(), interp.type_profiler());

    const auto full = opcodes_of(compiled.functions[find_function_index(compiled, "full")]);
    EXPECT_TRUE(has(full, Opcode::CALL));
    EXPECT_FALSE(has(full, Opcode::CALL_GLOBAL));

    const auto short_call = opcodes_of(compiled.functions[find_function_index(compiled, "short_call")]);
    EXPECT_TRUE(has(short_call, Opcode::CALL_GLOBAL));
    EXPECT_FALSE(has(short_call, Opcode::CALL));
}
