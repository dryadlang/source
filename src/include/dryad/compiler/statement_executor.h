#ifndef DRYAD_COMPILER_STATEMENT_EXECUTOR_H
#define DRYAD_COMPILER_STATEMENT_EXECUTOR_H

#include "dryad/compiler/ast.h"
#include "dryad/runtime/environment.h"
#include "dryad/runtime/value.h"
#include <memory>

namespace dryad {

class Interpreter;

// How a statement finished. break/continue/return used to be C++
// exceptions; unwinding cost several microseconds per function call, so they
// are now ordinary return values that loops and function bodies inspect.
enum class Flow {
    Normal,
    Break,
    Continue,
    Return
};

class StatementExecutor {
public:
    explicit StatementExecutor(Interpreter* interpreter);

    Flow execute(Statement* stmt);
    Flow execute_block(const std::vector<std::unique_ptr<Statement>>& statements,
                       std::shared_ptr<Environment> env);

    // The value of the last `return` (valid when a call returned Flow::Return).
    Value take_return_value() { return std::move(return_value_); }

private:
    Interpreter* interpreter_;
    Value return_value_;

    void execute_expression(ExpressionStatement* stmt);
    void execute_variable_declaration(VariableDeclaration* stmt);
    void execute_function_declaration(FunctionDeclaration* stmt);
    void execute_class_declaration(ClassDeclaration* stmt);
    void execute_interface_declaration(InterfaceDeclaration* stmt);
    Flow execute_block_statement(BlockStatement* stmt);
    Flow execute_if(IfStatement* stmt);
    Flow execute_while(WhileStatement* stmt);
    Flow execute_for(ForStatement* stmt);
    Flow execute_return(ReturnStatement* stmt);
    void execute_import(ImportDeclaration* stmt);
    void execute_export_from(ExportFromDeclaration* stmt);
    Flow execute_compile_block(CompileBlockStatement* stmt);
};

} // namespace dryad

#endif // DRYAD_COMPILER_STATEMENT_EXECUTOR_H