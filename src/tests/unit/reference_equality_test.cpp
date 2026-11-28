#include <gtest/gtest.h>
#include "dryad/compiler/interpreter.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include "dryad/runtime/value.h"
#include <string>

using namespace dryad;

namespace {

std::string run_script(const std::string& source, bool bytecode) {
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto program = parser.parse();
    Interpreter interp;
    if (bytecode) {
        interp.set_default_execution_mode(ExecutionMode::Bytecode);
    }
    testing::internal::CaptureStdout();
    interp.execute(program.get());
    return testing::internal::GetCapturedStdout();
}

// One line per comparison, so a failure shows which one changed.
const char* kEqualityScript = R"(
class Box { constructor(v) { this.v = v; } }
function f() { return 1; }
function g() { return 1; }
function check() {
    let a = new Box(1);
    let alias = a;
    let arr = [1];
    let arrAlias = arr;
    let obj = __runtime_create_object();
    let objAlias = obj;
    let h = f;
    print(a == alias);
    print(a == new Box(1));
    print(a != alias);
    print(a != new Box(1));
    print(arr == arrAlias);
    print(arr == [1]);
    print(obj == objAlias);
    print(obj == __runtime_create_object());
    print(h == f);
    print(f == g);
    print(Box == Box);
    print(a == null);
    print(1 == 1.0);
    print("x" == "x");
    return 0;
}
check();
)";

const char* kExpected =
    "true\nfalse\nfalse\ntrue\n"
    "true\nfalse\ntrue\nfalse\n"
    "true\nfalse\ntrue\nfalse\n"
    "false\ntrue\n";

} // namespace

TEST(ReferenceEqualityTest, ValuesCompareReferencesByIdentity) {
    Value array = Value::create_array();
    Value same = array;
    EXPECT_TRUE(array.equals(same));
    EXPECT_FALSE(array.equals(Value::create_array()));
    Value object = Value::create_object();
    EXPECT_TRUE(object.equals(Value(object)));
    EXPECT_FALSE(object.equals(Value::create_object()));
    EXPECT_TRUE(Value("a").equals(Value("a")));
    EXPECT_FALSE(Value(static_cast<int64_t>(1)).equals(Value(1.0)));
    EXPECT_TRUE(Value().equals(Value()));
}

TEST(ReferenceEqualityTest, InterpreterComparesReferencesByIdentity) {
    EXPECT_EQ(run_script(kEqualityScript, false), kExpected);
}

TEST(ReferenceEqualityTest, VmComparesReferencesByIdentity) {
    EXPECT_EQ(run_script(kEqualityScript, true), kExpected);
}
