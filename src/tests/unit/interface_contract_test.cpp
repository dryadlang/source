#include <gtest/gtest.h>
#include "dryad/compiler/interpreter.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include "dryad/common/utils.h"

#include <stdexcept>
#include <string>

using namespace dryad;

// Contracts: `instanceof`, interface inheritance and implementation checks.
// These are what lets a library define a contract (e.g. IDbConnection) that
// other packages implement and callers test for at runtime.

namespace {

Value run_and_get(const std::string& code, const std::string& name) {
    Lexer lexer(code);
    Parser parser(lexer.tokenize());
    auto program = parser.parse();
    if (parser.has_error()) {
        throw std::runtime_error(parser.error_message());
    }
    Interpreter interpreter;
    interpreter.execute(program.get());
    return interpreter.global_env()->get(name);
}

std::string error_of(const std::string& code) {
    try {
        Lexer lexer(code);
        Parser parser(lexer.tokenize());
        auto program = parser.parse();
        if (parser.has_error()) {
            return "parse: " + parser.error_message();
        }
        Interpreter interpreter;
        interpreter.execute(program.get());
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

const char* kShapes = R"(
    interface IReader { read(count); }
    interface IWriter { write(data); }
    interface IStream extends IReader, IWriter { close(); }
    class Base {}
    class Pipe extends Base implements IStream {
        read(count) { return count; }
        write(data) { return null; }
        close() { return null; }
    }
    class Child extends Pipe {}
    class Other {}
)";

bool flag(const std::string& expression) {
    return run_and_get(std::string(kShapes) + "let result = " + expression + ";", "result").as_boolean();
}

} // namespace

TEST(InterfaceContractTest, InstanceofMatchesTheClassAndItsAncestors) {
    EXPECT_TRUE(flag("new Pipe() instanceof Pipe"));
    EXPECT_TRUE(flag("new Pipe() instanceof Base"));
    EXPECT_TRUE(flag("new Child() instanceof Pipe"));
    EXPECT_TRUE(flag("new Child() instanceof Base"));
    EXPECT_FALSE(flag("new Pipe() instanceof Child"));
    EXPECT_FALSE(flag("new Pipe() instanceof Other"));
}

TEST(InterfaceContractTest, InstanceofMatchesImplementedAndInheritedInterfaces) {
    EXPECT_TRUE(flag("new Pipe() instanceof IStream"));
    EXPECT_TRUE(flag("new Pipe() instanceof IReader"));
    EXPECT_TRUE(flag("new Pipe() instanceof IWriter"));
    EXPECT_TRUE(flag("new Child() instanceof IReader"));  // through the superclass
    EXPECT_FALSE(flag("new Other() instanceof IReader"));
}

TEST(InterfaceContractTest, InstanceofIsFalseForNonInstances) {
    EXPECT_FALSE(flag("null instanceof IReader"));
    EXPECT_FALSE(flag("5 instanceof Pipe"));
    EXPECT_FALSE(flag("\"text\" instanceof Pipe"));
    EXPECT_FALSE(flag("[1] instanceof Pipe"));
    EXPECT_FALSE(flag("Pipe instanceof Pipe"));  // the class itself is not an instance
}

TEST(InterfaceContractTest, InstanceofBindsLikeAComparison) {
    EXPECT_TRUE(flag("new Pipe() instanceof IReader && !(new Other() instanceof IReader)"));
    EXPECT_TRUE(flag("(new Pipe() instanceof IReader) == true"));
}

TEST(InterfaceContractTest, InstanceofNeedsAClassOrInterfaceOnTheRight) {
    EXPECT_NE(error_of(std::string(kShapes) + "let x = new Pipe() instanceof 5;")
                  .find("Right-hand side of 'instanceof' must be a class or interface"),
              std::string::npos);
}

TEST(InterfaceContractTest, InheritedInterfaceMembersMustBeImplemented) {
    const std::string message = error_of(R"(
        interface IReader { read(count); }
        interface IStream extends IReader { close(); }
        class Half implements IStream { close() { return null; } }
    )");
    EXPECT_NE(message.find("Class 'Half' must implement all abstract members"), std::string::npos) << message;
    EXPECT_NE(message.find("read"), std::string::npos) << message;
}

TEST(InterfaceContractTest, MissingMembersAreNamed) {
    const std::string message = error_of(R"(
        interface IShape { area(); perimeter(); }
        class Square implements IShape { area() { return 1; } }
    )");
    EXPECT_NE(message.find("missing: perimeter"), std::string::npos) << message;
}

TEST(InterfaceContractTest, ImplementationMustAcceptTheInterfaceParameters) {
    const std::string message = error_of(R"(
        interface IWriter { write(buffer, offset, count); }
        class Short implements IWriter { write(buffer) { return null; } }
    )");
    EXPECT_NE(message.find("Method 'write' of class 'Short' takes 1 parameter(s) but interface 'IWriter' declares 3"),
              std::string::npos) << message;
}

TEST(InterfaceContractTest, ExtraOrDefaultedParametersAreAllowed) {
    EXPECT_TRUE(run_and_get(R"(
        interface IWriter { write(data); }
        class Wide implements IWriter { write(data, flush = false) { return 1; } }
        let result = new Wide().write("x") == 1;
    )", "result").as_boolean());
}

TEST(InterfaceContractTest, InterfacesCanOnlyExtendInterfaces) {
    EXPECT_NE(error_of(R"(
        class Base {}
        interface IBad extends Base { a(); }
    )").find("Interface 'IBad' can only extend interfaces, not 'Base'"), std::string::npos);
    EXPECT_NE(error_of("interface IBad extends IMissing { a(); }").find("IMissing"), std::string::npos);
}

TEST(InterfaceContractTest, InterfacesCannotBeInstantiated) {
    EXPECT_NE(error_of("interface IA { a(); }\nlet x = new IA();").find("Cannot instantiate interface: IA"),
              std::string::npos);
}

TEST(InterfaceContractTest, InterfaceMethodsMayUseContextualKeywordNames) {
    EXPECT_TRUE(run_and_get(R"(
        interface IKeyed { get(key); set(key, value); delete(key); readonly count: number; }
        class Box implements IKeyed {
            constructor() { this._v = null; }
            count: number { get { return 1; } }
            get(key) { return this._v; }
            set(key, value) { this._v = value; return null; }
            delete(key) { return true; }
        }
        let b = new Box();
        b.set("k", 7);
        let result = b.get("k") == 7 && b instanceof IKeyed && b.count == 1;
    )", "result").as_boolean());
}
