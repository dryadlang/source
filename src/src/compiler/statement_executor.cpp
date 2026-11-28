#include "dryad/compiler/statement_executor.h"
#include "dryad/compiler/execution_engine.h"
#include "dryad/compiler/interpreter.h"
#include "dryad/runtime/function.h"
#include "dryad/runtime/class.h"
#include "dryad/common/utils.h"
#include <algorithm>
#include <unordered_set>

namespace dryad {

namespace {

constexpr size_t kMaxInheritanceDepth = 256;

void register_property_accessor(const std::shared_ptr<DryadClass>& klass,
                                PropertyDeclaration* property_decl,
                                Interpreter* interpreter,
                                bool is_getter) {
    std::unique_ptr<BlockStatement> body = is_getter ? std::move(property_decl->getter_body)
                                                     : std::move(property_decl->setter_body);
    if (!body) {
        return;
    }

    std::vector<Parameter> parameters;
    if (!is_getter) {
        parameters.push_back(Parameter{property_decl->setter_parameter, property_decl->type_annotation, nullptr});
    }

    auto func_decl = std::make_unique<FunctionDeclaration>(
        property_decl->name,
        std::move(parameters),
        std::move(body),
        "",
        false,
        false,
        false
    );

    auto accessor_func = std::make_shared<DryadFunction>(
        func_decl.get(),
        interpreter->current_env(),
        klass
    );

    if (is_getter) {
        klass->getters[property_decl->name] = accessor_func;
    } else {
        klass->setters[property_decl->name] = accessor_func;
    }

    klass->owned_declarations.push_back(std::move(func_decl));
}

void validate_inheritance_chain(const std::string& class_name, const std::shared_ptr<DryadClass>& super) {
    std::unordered_set<std::string> seen;
    seen.insert(class_name);

    size_t depth = 0;
    auto current = super;
    while (current) {
        if (seen.count(current->name) != 0) {
            throw DryadException("Circular inheritance detected involving class '" + class_name + "'");
        }
        seen.insert(current->name);
        if (++depth > kMaxInheritanceDepth) {
            throw DryadException("Inheritance depth limit exceeded for class '" + class_name + "'");
        }
        current = current->super_class;
    }
}

// The interface named `name` in the current environment, or an error naming
// `context` (the declaring class or interface).
std::shared_ptr<DryadClass> resolve_interface(Interpreter* interpreter, const std::string& name) {
    Value value = interpreter->current_env()->get(name);
    if (!value.is_class()) {
        throw DryadException("Interface is not defined: " + name);
    }
    return value.as_class();
}

// Adds an interface's abstract members (and their arities) to `target`.
void inherit_contract(DryadClass& target, const DryadClass& iface) {
    target.abstract_methods.insert(iface.abstract_methods.begin(), iface.abstract_methods.end());
    target.abstract_properties.insert(iface.abstract_properties.begin(), iface.abstract_properties.end());
    for (const auto& entry : iface.abstract_method_arity) {
        target.abstract_method_arity.insert(entry);
    }
}

// "a, b, c" (sorted) for an error message.
std::string sorted_list(const std::unordered_set<std::string>& names) {
    std::vector<std::string> sorted(names.begin(), names.end());
    std::sort(sorted.begin(), sorted.end());
    std::string out;
    for (const auto& name : sorted) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name;
    }
    return out;
}

// Every implemented method must accept at least as many arguments as the
// contract declares (extra parameters, e.g. with defaults, are fine).
void check_method_arities(const DryadClass& klass) {
    for (const auto& [name, declared] : klass.abstract_method_arity) {
        auto it = klass.methods.find(name);
        if (it == klass.methods.end()) {
            continue;  // inherited or abstract: checked where it is defined
        }
        auto function = std::dynamic_pointer_cast<DryadFunction>(it->second);
        if (!function || !function->declaration()) {
            continue;
        }
        const size_t accepted = function->declaration()->parameters.size();
        if (accepted < declared.first) {
            throw DryadException("Method '" + name + "' of class '" + klass.name + "' takes " +
                                 std::to_string(accepted) + " parameter(s) but interface '" +
                                 declared.second + "' declares " + std::to_string(declared.first));
        }
    }
}

} // namespace

StatementExecutor::StatementExecutor(Interpreter* interpreter)
    : interpreter_(interpreter) {}

Flow StatementExecutor::execute(Statement* stmt) {
    switch (stmt->type) {
        case ASTNodeType::ExpressionStatement:
            execute_expression(static_cast<ExpressionStatement*>(stmt));
            return Flow::Normal;

        case ASTNodeType::VariableDeclaration:
            execute_variable_declaration(static_cast<VariableDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::FunctionDeclaration:
            execute_function_declaration(static_cast<FunctionDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::ClassDeclaration:
            execute_class_declaration(static_cast<ClassDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::InterfaceDeclaration:
            execute_interface_declaration(static_cast<InterfaceDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::BlockStatement:
            return execute_block_statement(static_cast<BlockStatement*>(stmt));

        case ASTNodeType::IfStatement:
            return execute_if(static_cast<IfStatement*>(stmt));

        case ASTNodeType::WhileStatement:
            return execute_while(static_cast<WhileStatement*>(stmt));

        case ASTNodeType::ForStatement:
            return execute_for(static_cast<ForStatement*>(stmt));

        case ASTNodeType::BreakStatement:
            return Flow::Break;

        case ASTNodeType::ContinueStatement:
            return Flow::Continue;

        case ASTNodeType::ReturnStatement:
            return execute_return(static_cast<ReturnStatement*>(stmt));

        case ASTNodeType::ImportDeclaration:
            execute_import(static_cast<ImportDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::ExportDeclaration:
            execute_export_from(static_cast<ExportFromDeclaration*>(stmt));
            return Flow::Normal;

        case ASTNodeType::CompileBlockStatement:
            return execute_compile_block(static_cast<CompileBlockStatement*>(stmt));

        default:
            throw DryadException("Unknown statement type");
    }
}

void StatementExecutor::execute_expression(ExpressionStatement* stmt) {
    interpreter_->evaluate(stmt->expression.get());
}

void StatementExecutor::execute_variable_declaration(VariableDeclaration* stmt) {
    Value value;
    if (stmt->initializer) {
        value = interpreter_->evaluate(stmt->initializer.get());
    }
    interpreter_->current_env()->define(stmt->name, value);
    interpreter_->type_profiler().observe_slot(stmt->name, value, stmt->type_annotation);
}

void StatementExecutor::execute_function_declaration(FunctionDeclaration* stmt) {
    auto func = std::make_shared<DryadFunction>(stmt, interpreter_->current_env());
    interpreter_->current_env()->define(stmt->name, Value(func));
}

Flow StatementExecutor::execute_block_statement(BlockStatement* stmt) {
    auto block_env = std::make_shared<Environment>(interpreter_->current_env());
    return execute_block(stmt->statements, block_env);
}

Flow StatementExecutor::execute_block(const std::vector<std::unique_ptr<Statement>>& statements,
                                      std::shared_ptr<Environment> env) {
    auto previous = interpreter_->current_env();
    interpreter_->set_current_env(std::move(env));

    Flow flow = Flow::Normal;
    try {
        for (auto& statement : statements) {
            flow = execute(statement.get());
            if (flow != Flow::Normal) {
                break;
            }
        }
    } catch (...) {
        interpreter_->set_current_env(previous);
        throw;
    }

    interpreter_->set_current_env(previous);
    return flow;
}

namespace {

// Branch-site ids for the type profiler. Built only while profiling a
// function: formatting a string per executed `if` was measurable.
std::string branch_site(const char* kind, const Statement* stmt) {
    return std::string(kind) + "@" + std::to_string(stmt->location.line);
}

} // namespace

Flow StatementExecutor::execute_if(IfStatement* stmt) {
    Value condition = interpreter_->evaluate(stmt->condition.get());
    const bool taken = condition.is_truthy();
    auto& profiler = interpreter_->type_profiler();
    if (profiler.active()) {
        profiler.observe_branch(branch_site("if", stmt), taken);
    }

    if (taken) {
        return execute(stmt->then_branch.get());
    }
    if (stmt->else_branch) {
        return execute(stmt->else_branch.get());
    }
    return Flow::Normal;
}

Flow StatementExecutor::execute_while(WhileStatement* stmt) {
    auto& profiler = interpreter_->type_profiler();
    std::string site;
    while (true) {
        Value condition = interpreter_->evaluate(stmt->condition.get());
        const bool taken = condition.is_truthy();
        if (profiler.active()) {
            if (site.empty()) {
                site = branch_site("while", stmt);
            }
            profiler.observe_branch(site, taken);
        }
        if (!taken) {
            break;
        }

        const Flow flow = execute(stmt->body.get());
        if (flow == Flow::Break) {
            break;
        }
        if (flow == Flow::Return) {
            return flow;
        }
    }
    return Flow::Normal;
}

Flow StatementExecutor::execute_for(ForStatement* stmt) {
    auto& profiler = interpreter_->type_profiler();
    std::string site;
    if (stmt->initializer) {
        const Flow init = execute(stmt->initializer.get());
        if (init != Flow::Normal) {
            return init;
        }
    }
    while (true) {
        if (stmt->condition) {
            Value condition = interpreter_->evaluate(stmt->condition.get());
            const bool taken = condition.is_truthy();
            if (profiler.active()) {
                if (site.empty()) {
                    site = branch_site("for", stmt);
                }
                profiler.observe_branch(site, taken);
            }
            if (!taken) {
                break;
            }
        }
        const Flow flow = execute(stmt->body.get());
        if (flow == Flow::Break) {
            break;
        }
        if (flow == Flow::Return) {
            return flow;
        }
        if (stmt->increment) {
            interpreter_->evaluate(stmt->increment.get());
        }
    }
    return Flow::Normal;
}

Flow StatementExecutor::execute_return(ReturnStatement* stmt) {
    Value value;
    if (stmt->value) {
        value = interpreter_->evaluate(stmt->value.get());
    }
    return_value_ = std::move(value);
    return Flow::Return;
}

void StatementExecutor::execute_import(ImportDeclaration* stmt) {
    interpreter_->module_loader().execute_import(stmt, interpreter_);
}

void StatementExecutor::execute_export_from(ExportFromDeclaration* stmt) {
    interpreter_->module_loader().execute_export_from(stmt, interpreter_);
}

Flow StatementExecutor::execute_compile_block(CompileBlockStatement* stmt) {
    auto& engine = interpreter_->execution_engine();
    engine.push_scope_mode(stmt->mode);
    auto block_env = std::make_shared<Environment>(interpreter_->current_env());
    Flow flow = Flow::Normal;
    try {
        flow = execute_block(stmt->body->statements, block_env);
    } catch (...) {
        engine.pop_scope_mode();
        throw;
    }
    engine.pop_scope_mode();
    return flow;
}

void StatementExecutor::execute_interface_declaration(InterfaceDeclaration* stmt) {
    auto iface = std::make_shared<DryadClass>(stmt->name);
    iface->is_interface = true;
    iface->is_abstract = true;

    for (const auto& property_decl : stmt->properties) {
        iface->abstract_properties.insert(property_decl->name);
        if (property_decl->is_readonly) {
            iface->readonly_properties.insert(property_decl->name);
        }
    }

    for (const auto& base_name : stmt->extends) {
        auto base = resolve_interface(interpreter_, base_name);
        if (!base->is_interface) {
            throw DryadException("Interface '" + stmt->name + "' can only extend interfaces, not '" +
                                 base_name + "'");
        }
        inherit_contract(*iface, *base);
        iface->interfaces.push_back(base);
    }

    for (const auto& method_decl : stmt->methods) {
        iface->abstract_methods.insert(method_decl->name);
        iface->abstract_method_arity[method_decl->name] = {method_decl->parameters.size(), stmt->name};
    }

    interpreter_->current_env()->define(stmt->name, Value(iface));
}

void StatementExecutor::execute_class_declaration(ClassDeclaration* stmt) {
    std::shared_ptr<DryadClass> super;
    if (!stmt->super_class.empty()) {
        Value super_value = interpreter_->current_env()->get(stmt->super_class);
        if (!super_value.is_class()) {
            throw DryadException("Superclass is not a class: " + stmt->super_class);
        }
        super = super_value.as_class();
        if (super->is_interface) {
            throw DryadException("Cannot extend interface: " + stmt->super_class);
        }
        validate_inheritance_chain(stmt->name, super);
    }

    auto klass = std::make_shared<DryadClass>(stmt->name, super);
    klass->is_abstract = stmt->is_abstract;

    if (super) {
        klass->abstract_methods = super->abstract_methods;
        klass->abstract_method_arity = super->abstract_method_arity;
        klass->abstract_properties = super->abstract_properties;
        klass->readonly_properties = super->readonly_properties;
    }

    for (const auto& iface_name : stmt->interfaces) {
        Value iface_value = interpreter_->current_env()->get(iface_name);
        if (!iface_value.is_class()) {
            throw DryadException("Interface is not defined: " + iface_name);
        }
        auto iface = iface_value.as_class();
        if (!iface->is_interface) {
            throw DryadException("'" + iface_name + "' is not an interface");
        }
        inherit_contract(*klass, *iface);
        klass->interfaces.push_back(iface);
    }

    for (auto& property_decl : stmt->properties) {
        if (property_decl->is_abstract) {
            if (!stmt->is_abstract && !super) {
                throw DryadException("Abstract properties are only allowed in abstract classes");
            }
            klass->abstract_properties.insert(property_decl->name);
            continue;
        }

        klass->properties.insert(property_decl->name);
        klass->abstract_properties.erase(property_decl->name);
        klass->abstract_methods.erase(property_decl->name);

        if (property_decl->is_readonly) {
            klass->readonly_properties.insert(property_decl->name);
        }
        if (!property_decl->type_annotation.empty()) {
            klass->property_types[property_decl->name] = property_decl->type_annotation;
        }

        if (property_decl->has_getter && property_decl->getter_body) {
            register_property_accessor(klass, property_decl.get(), interpreter_, true);
        }
        if (property_decl->has_setter && property_decl->setter_body) {
            register_property_accessor(klass, property_decl.get(), interpreter_, false);
        }
    }

    for (auto& method_decl : stmt->methods) {
        if (method_decl->is_abstract) {
            if (!stmt->is_abstract && !super) {
                throw DryadException("Abstract methods are only allowed in abstract classes");
            }
            klass->abstract_methods.insert(method_decl->name);
            klass->abstract_method_arity[method_decl->name] = {method_decl->parameters.size(), stmt->name};
            continue;
        }

        if (!method_decl->body) {
            throw DryadException("Method '" + method_decl->name + "' is missing a body");
        }

        auto func_decl = std::make_unique<FunctionDeclaration>(
            method_decl->name,
            std::move(method_decl->parameters),
            std::move(method_decl->body),
            "",
            false,
            false,
            false
        );

        auto method_func = std::make_shared<DryadFunction>(
            func_decl.get(),
            interpreter_->current_env(),
            klass
        );

        klass->abstract_methods.erase(method_decl->name);
        klass->abstract_properties.erase(method_decl->name);

        if (method_decl->is_getter) {
            klass->getters[method_decl->name] = method_func;
        } else if (method_decl->is_setter) {
            klass->setters[method_decl->name] = method_func;
        } else if (method_decl->is_constructor) {
            klass->constructor = method_func;
        } else {
            klass->methods[method_decl->name] = method_func;
        }

        klass->owned_declarations.push_back(std::move(func_decl));
    }

    for (const auto& member_name : std::vector<std::string>(klass->abstract_methods.begin(), klass->abstract_methods.end())) {
        if (klass->has_member(member_name)) {
            klass->abstract_methods.erase(member_name);
        }
    }
    for (const auto& property_name : std::vector<std::string>(klass->abstract_properties.begin(), klass->abstract_properties.end())) {
        if (klass->has_member(property_name)) {
            klass->abstract_properties.erase(property_name);
        }
    }

    if (!stmt->is_abstract && (!klass->abstract_methods.empty() || !klass->abstract_properties.empty())) {
        std::unordered_set<std::string> missing = klass->abstract_methods;
        missing.insert(klass->abstract_properties.begin(), klass->abstract_properties.end());
        throw DryadException("Class '" + stmt->name + "' must implement all abstract members (missing: " +
                             sorted_list(missing) + ")");
    }
    check_method_arities(*klass);

    interpreter_->current_env()->define(stmt->name, Value(klass));
}

} // namespace dryad
