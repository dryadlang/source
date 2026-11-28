#include <gtest/gtest.h>
#include "dryad/common/utils.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include "dryad/compiler/interpreter.h"

using namespace dryad;

Value run(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    return Value();
}

Value evaluate(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    
    if (!program->statements.empty()) {
        auto* expr_stmt = dynamic_cast<ExpressionStatement*>(program->statements[0].get());
        if (expr_stmt) {
            return interp.evaluate(expr_stmt->expression.get());
        }
    }
    
    return Value();
}

TEST(InterpreterTest, IntegerLiteral) {
    Value result = evaluate("42;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 42);
}

TEST(InterpreterTest, FloatLiteral) {
    Value result = evaluate("3.14;");
    EXPECT_TRUE(result.is_float());
    EXPECT_DOUBLE_EQ(result.as_float(), 3.14);
}

TEST(InterpreterTest, StringLiteral) {
    Value result = evaluate("\"hello\";");
    EXPECT_TRUE(result.is_string());
    EXPECT_EQ(result.as_string(), "hello");
}

TEST(InterpreterTest, BooleanLiterals) {
    Value true_val = evaluate("true;");
    EXPECT_TRUE(true_val.is_boolean());
    EXPECT_TRUE(true_val.as_boolean());
    
    Value false_val = evaluate("false;");
    EXPECT_TRUE(false_val.is_boolean());
    EXPECT_FALSE(false_val.as_boolean());
}

TEST(InterpreterTest, NullLiteral) {
    Value result = evaluate("null;");
    EXPECT_TRUE(result.is_null());
}

TEST(InterpreterTest, Addition) {
    Value result = evaluate("1 + 2;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 3);
}

TEST(InterpreterTest, Subtraction) {
    Value result = evaluate("10 - 3;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 7);
}

TEST(InterpreterTest, Multiplication) {
    Value result = evaluate("4 * 5;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 20);
}

TEST(InterpreterTest, Division) {
    Value result = evaluate("15 / 3;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 5);
}

TEST(InterpreterTest, Modulo) {
    Value result = evaluate("17 % 5;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 2);
}

TEST(InterpreterTest, FloatArithmetic) {
    Value result = evaluate("3.5 + 2.5;");
    EXPECT_TRUE(result.is_float());
    EXPECT_DOUBLE_EQ(result.as_float(), 6.0);
}

TEST(InterpreterTest, MixedArithmetic) {
    Value result = evaluate("5 + 2.5;");
    EXPECT_TRUE(result.is_float());
    EXPECT_DOUBLE_EQ(result.as_float(), 7.5);
}

TEST(InterpreterTest, StringConcatenation) {
    Value result = evaluate("\"hello\" + \" world\";");
    EXPECT_TRUE(result.is_string());
    EXPECT_EQ(result.as_string(), "hello world");
}

TEST(InterpreterTest, OperatorPrecedence) {
    Value result = evaluate("2 + 3 * 4;");
    EXPECT_EQ(result.as_integer(), 14);
}

TEST(InterpreterTest, UnaryMinus) {
    Value result = evaluate("-42;");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), -42);
}

TEST(InterpreterTest, UnaryNot) {
    Value result1 = evaluate("!true;");
    EXPECT_TRUE(result1.is_boolean());
    EXPECT_FALSE(result1.as_boolean());
    
    Value result2 = evaluate("!false;");
    EXPECT_TRUE(result2.as_boolean());
}

TEST(InterpreterTest, Comparison) {
    EXPECT_TRUE(evaluate("5 > 3;").as_boolean());
    EXPECT_FALSE(evaluate("3 > 5;").as_boolean());
    EXPECT_TRUE(evaluate("5 >= 5;").as_boolean());
    EXPECT_TRUE(evaluate("3 < 5;").as_boolean());
    EXPECT_FALSE(evaluate("5 < 3;").as_boolean());
    EXPECT_TRUE(evaluate("5 <= 5;").as_boolean());
}

TEST(InterpreterTest, Equality) {
    EXPECT_TRUE(evaluate("5 == 5;").as_boolean());
    EXPECT_FALSE(evaluate("5 == 3;").as_boolean());
    EXPECT_TRUE(evaluate("5 != 3;").as_boolean());
    EXPECT_FALSE(evaluate("5 != 5;").as_boolean());
    
    EXPECT_TRUE(evaluate("\"hello\" == \"hello\";").as_boolean());
    EXPECT_FALSE(evaluate("\"hello\" == \"world\";").as_boolean());
}

TEST(InterpreterTest, LogicalAnd) {
    EXPECT_TRUE(evaluate("true && true;").as_boolean());
    EXPECT_FALSE(evaluate("true && false;").as_boolean());
    EXPECT_FALSE(evaluate("false && true;").as_boolean());
    EXPECT_FALSE(evaluate("false && false;").as_boolean());
}

TEST(InterpreterTest, LogicalOr) {
    EXPECT_TRUE(evaluate("true || true;").as_boolean());
    EXPECT_TRUE(evaluate("true || false;").as_boolean());
    EXPECT_TRUE(evaluate("false || true;").as_boolean());
    EXPECT_FALSE(evaluate("false || false;").as_boolean());
}

TEST(InterpreterTest, LogicalOperatorsShortCircuit) {
    const std::string source = R"(
        let hit = 0;
        function boom() {
            hit = 1;
            return 1;
        }
        let and_ok = false && boom();
        let or_ok = true || boom();
    )";

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();

    Interpreter interp;
    interp.execute(program.get());

    EXPECT_EQ(interp.global_env()->get("hit").as_integer(), 0);
    EXPECT_FALSE(interp.global_env()->get("and_ok").is_truthy());
    EXPECT_TRUE(interp.global_env()->get("or_ok").is_truthy());
    EXPECT_EQ(evaluate("true && 10;").as_integer(), 10);
    EXPECT_EQ(evaluate("false || 20;").as_integer(), 20);
}

TEST(InterpreterTest, IntegerDivisionByZeroThrows) {
    EXPECT_THROW(evaluate("1 / 0;"), DryadException);
    EXPECT_THROW(evaluate("1 % 0;"), DryadException);
}

TEST(InterpreterTest, VariableDeclaration) {
    run("let x = 42;");
}

TEST(InterpreterTest, VariableAccess) {
    Lexer lexer("let x = 42; x;");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    Value result = interp.global_env()->get("x");
    EXPECT_TRUE(result.is_integer());
    EXPECT_EQ(result.as_integer(), 42);
}

TEST(InterpreterTest, MultipleVariables) {
    Lexer lexer("let x = 10; let y = 20;");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("x").as_integer(), 10);
    EXPECT_EQ(interp.global_env()->get("y").as_integer(), 20);
}

TEST(InterpreterTest, VariableExpression) {
    Lexer lexer("let a = 5; let b = 10; let c = a + b;");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("c").as_integer(), 15);
}

TEST(InterpreterTest, IfStatementTrue) {
    Lexer lexer("if (true) { let x = 1; }");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
}

TEST(InterpreterTest, IfStatementCondition) {
    Lexer lexer("if (5 > 3) { let result = 1; }");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
}

TEST(InterpreterTest, BlockScope) {
    Lexer lexer("let x = 1; { let x = 2; }");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("x").as_integer(), 1);
}

TEST(InterpreterTest, ComplexExpression) {
    Value result = evaluate("(5 + 3) * (10 - 2);");
    EXPECT_EQ(result.as_integer(), 64);
}

TEST(InterpreterTest, TruthyValues) {
    EXPECT_TRUE(evaluate("true;").is_truthy());
    EXPECT_FALSE(evaluate("false;").is_truthy());
    EXPECT_FALSE(evaluate("null;").is_truthy());
    EXPECT_FALSE(evaluate("0;").is_truthy());
    EXPECT_TRUE(evaluate("1;").is_truthy());
    EXPECT_FALSE(evaluate("\"\";").is_truthy());
    EXPECT_TRUE(evaluate("\"hello\";").is_truthy());
}

TEST(InterpreterTest, AssignmentExpression) {
    Lexer lexer("let x = 10; x = 20;");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("x").as_integer(), 20);
}

TEST(InterpreterTest, FunctionDeclaration) {
    Lexer lexer("function add(a, b) { return a + b; }");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_TRUE(interp.global_env()->get("add").is_function());
}

TEST(InterpreterTest, FunctionCall) {
    Lexer lexer("function double(x) { return x * 2; } let result = double(5);");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("result").as_integer(), 10);
}

TEST(InterpreterTest, FunctionWithMultipleParameters) {
    Lexer lexer("function add(a, b) { return a + b; } let sum = add(3, 7);");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("sum").as_integer(), 10);
}

TEST(InterpreterTest, FunctionClosure) {
    Lexer lexer("let x = 10; function getX() { return x; } let result = getX();");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("result").as_integer(), 10);
}

TEST(InterpreterTest, RecursiveFunction) {
    Lexer lexer(R"(
        function factorial(n) {
            if (n <= 1) {
                return 1;
            }
            return n * factorial(n - 1);
        }
        let result = factorial(5);
    )");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    interp.execute(program.get());
    
    EXPECT_EQ(interp.global_env()->get("result").as_integer(), 120);
}

TEST(InterpreterTest, NativePrintFunction) {
    Lexer lexer("print(\"Hello\", \"World\");");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    
    Interpreter interp;
    
    testing::internal::CaptureStdout();
    interp.execute(program.get());
    std::string output = testing::internal::GetCapturedStdout();
    
    EXPECT_EQ(output, "Hello World\n");
}


// --- Control flow (break/continue/return are values, not C++ exceptions) ---

static Value run_result(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    Interpreter interp;
    interp.execute(program.get());
    return interp.global_env()->get("result");
}

TEST(InterpreterControlFlowTest, ReturnFromNestedLoopsAndBlocks) {
    Value v = run_result(R"(
        function find(limit) {
            let i = 0;
            while (i < limit) {
                let j = 0;
                while (j < limit) {
                    if (i * j == 12) {
                        { return i * 100 + j; }
                    }
                    j = j + 1;
                }
                i = i + 1;
            }
            return -1;
        }
        let result = find(10);
    )");
    EXPECT_EQ(v.as_integer(), 206);
}

TEST(InterpreterControlFlowTest, BreakAndContinueOnlyAffectTheInnermostLoop) {
    Value v = run_result(R"(
        let result = 0;
        let i = 0;
        while (i < 5) {
            i = i + 1;
            if (i == 2) { continue; }
            let j = 0;
            while (true) {
                j = j + 1;
                if (j > 3) { break; }
                result = result + 1;
            }
            if (i == 4) { break; }
        }
        result = result * 10 + i;
    )");
    EXPECT_EQ(v.as_integer(), 94);  // i = 1, 3, 4 each add 3; stops at i == 4
}

TEST(InterpreterControlFlowTest, ForContinueStillRunsTheIncrement) {
    Value v = run_result(R"(
        let result = 0;
        for (let i = 0; i < 10; i = i + 1) {
            if (i % 2 == 0) { continue; }
            if (i > 7) { break; }
            result = result + i;
        }
    )");
    EXPECT_EQ(v.as_integer(), 1 + 3 + 5 + 7);
}

TEST(InterpreterControlFlowTest, ReturnInsideForInsideFunction) {
    Value v = run_result(R"(
        function firstOver(n) {
            for (let i = 0; i < 100; i = i + 1) {
                if (i * i > n) { return i; }
            }
            return null;
        }
        let result = firstOver(50) * 10 + firstOver(0);
    )");
    EXPECT_EQ(v.as_integer(), 81);
}

TEST(InterpreterControlFlowTest, BareReturnYieldsNullAndEndsTheBody) {
    Value v = run_result(R"(
        let result = 0;
        function f() { result = 1; return; result = 2; }
        let r = f();
        if (r == null) { result = result + 10; }
    )");
    EXPECT_EQ(v.as_integer(), 11);
}

TEST(InterpreterControlFlowTest, ReturnInConstructorEndsItEarly) {
    Value v = run_result(R"(
        class Box {
            constructor(x) {
                this.x = x;
                if (x > 0) { return; }
                this.x = 0 - 1;
            }
        }
        let result = new Box(5).x * 10 + new Box(0).x;
    )");
    EXPECT_EQ(v.as_integer(), 49);
}

TEST(InterpreterControlFlowTest, BreakInAFunctionDoesNotBreakTheCallersLoop) {
    // A `break` with no loop around it used to unwind into the caller and
    // silently break the caller's loop. It is now an error.
    Lexer lexer(R"(
        function f() { break; }
        let i = 0;
        while (i < 3) { f(); i = i + 1; }
    )");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    Interpreter interp;
    try {
        interp.execute(program.get());
        FAIL() << "expected an error";
    } catch (const DryadException& e) {
        EXPECT_NE(std::string(e.what()).find("'break' outside of a loop"), std::string::npos);
    }
}

TEST(InterpreterControlFlowTest, ContinueOutsideALoopIsAnError) {
    Lexer lexer("function f() { continue; } f();");
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    auto program = parser.parse();
    Interpreter interp;
    EXPECT_THROW(interp.execute(program.get()), DryadException);
}

TEST(InterpreterControlFlowTest, DeepRecursionReturnsValues) {
    Value v = run_result(R"(
        function sum(n) { if (n == 0) { return 0; } return n + sum(n - 1); }
        let result = sum(200);
    )");
    EXPECT_EQ(v.as_integer(), 20100);
}
