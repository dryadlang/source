#ifndef DRYAD_RUNTIME_CLASS_H
#define DRYAD_RUNTIME_CLASS_H

#include <string>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ClassInstance holds Values by value, so Value must be complete here; GCC 11
// rejects the instantiation otherwise.
#include "dryad/runtime/value.h"

namespace dryad {

class Value;
class Function;
class Environment;
class ClassInstance;

class DryadClass : public std::enable_shared_from_this<DryadClass> {
public:
    std::string name;
    std::shared_ptr<DryadClass> super_class;
    std::unordered_map<std::string, std::shared_ptr<Function>> methods;
    std::unordered_map<std::string, std::shared_ptr<Function>> getters;
    std::unordered_map<std::string, std::shared_ptr<Function>> setters;
    std::unordered_map<std::string, std::string> property_types;
    std::unordered_set<std::string> properties;
    std::unordered_set<std::string> readonly_properties;
    std::unordered_set<std::string> abstract_methods;
    std::unordered_set<std::string> abstract_properties;
    // For each abstract method (from interfaces and abstract classes): the
    // parameter count it is declared with and the type that declares it, so
    // implementations can be checked.
    std::unordered_map<std::string, std::pair<size_t, std::string>> abstract_method_arity;
    // Interfaces this class implements, or an interface's base interfaces.
    std::vector<std::shared_ptr<DryadClass>> interfaces;
    std::shared_ptr<Function> constructor;
    std::vector<std::unique_ptr<class FunctionDeclaration>> owned_declarations;
    bool is_abstract;
    bool is_interface;
    
    DryadClass(std::string name, std::shared_ptr<DryadClass> super = nullptr)
        : name(std::move(name)), super_class(std::move(super)), constructor(nullptr), is_abstract(false), is_interface(false) {}
    
    std::shared_ptr<Function> find_method(const std::string& method_name);
    std::shared_ptr<Function> find_getter(const std::string& property_name);
    std::shared_ptr<Function> find_setter(const std::string& property_name);
    bool is_readonly_property(const std::string& property_name) const;
    bool has_member(const std::string& member_name) const;
    // True when this class is `other`, inherits from it, or implements it
    // (directly, through a superclass, or through interface inheritance).
    bool is_subtype_of(const DryadClass* other) const;
    std::string find_property_type(const std::string& property_name) const;
    void run_constructor(const std::shared_ptr<ClassInstance>& instance,
                         const std::vector<Value>& args,
                         class Interpreter* interpreter);
    std::shared_ptr<ClassInstance> instantiate(const std::vector<Value>& args, class Interpreter* interpreter);
};

class ClassInstance {
public:
    std::shared_ptr<DryadClass> klass;
    std::unordered_map<std::string, Value> fields;
    
    ClassInstance(std::shared_ptr<DryadClass> klass)
        : klass(std::move(klass)) {}
    
    Value get(const std::string& name);
    void set(const std::string& name, const Value& value);
};

} // namespace dryad

#endif // DRYAD_RUNTIME_CLASS_H
