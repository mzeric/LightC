#include "symbol_table.h"

SymbolTable *g_symbol_table = nullptr;

SymbolTable::SymbolTable()
    : current_declspaces_(nullptr), declspace_stack_(nullptr) {}

void SymbolTable::push_scope() {
    declspace_stack_ = anode_cons(NULL, current_declspaces_, declspace_stack_);
    scope_maps_.push_back(std::map<std::string, anode>());
}

void SymbolTable::pop_scope() {
    current_declspaces_ = ANODE_VALUE(declspace_stack_);
    declspace_stack_ = ANODE_CHAIN(declspace_stack_);
    if (!scope_maps_.empty())
        scope_maps_.pop_back();
}

void SymbolTable::declare(anode decl) {
    current_declspaces_ = anode_cons(NULL, decl, current_declspaces_);
    if (scope_maps_.empty())
        scope_maps_.push_back(std::map<std::string, anode>());
    const char *name = get_symbol_name(decl);
    if (name)
        scope_maps_.back()[std::string(name)] = decl;
}

anode SymbolTable::lookup(const char *name) const {
    std::string key(name);
    for (auto it = scope_maps_.rbegin(); it != scope_maps_.rend(); ++it) {
        auto found = it->find(key);
        if (found != it->end())
            return found->second;
    }

    for (anode d = current_declspaces_; d; d = ANODE_CHAIN(d)) {
        anode val = ANODE_VALUE(d);
        if (!val) continue;
        if (compare_name(val, name) == 0)
            return val;
    }
    return nullptr;
}

anode SymbolTable::lookup_current(const char *name) const {
    if (!scope_maps_.empty()) {
        auto found = scope_maps_.back().find(std::string(name));
        if (found != scope_maps_.back().end())
            return found->second;
        return nullptr;
    }

    for (anode d = current_declspaces_; d; d = ANODE_CHAIN(d)) {
        anode val = ANODE_VALUE(d);
        if (!val) break;
        if (compare_name(val, name) == 0)
            return val;
    }
    return nullptr;
}

void SymbolTable::set_context(anode ctx) {
    current_declspaces_ = ctx;
    rebuild_current_scope_index();
}

void SymbolTable::register_typedef(const char *name, const lightc::Type *ty) {
    typedef_map_[std::string(name)] = ty;
}

bool SymbolTable::is_typedef_name(const char *name) const {
    return typedef_map_.find(std::string(name)) != typedef_map_.end();
}

const lightc::Type* SymbolTable::lookup_typedef(const char *name) const {
    auto it = typedef_map_.find(std::string(name));
    if (it != typedef_map_.end()) return it->second;
    return nullptr;
}

anode SymbolTable::get_identifier(anode node) {
    if (anode_code_class(anode_code(node)) == 'd')
        return decl_name(node);
    if (anode_code(node) == IDENTIFIER_NODE)
        return node;
    return nullptr;
}

const char *SymbolTable::get_symbol_name(anode node) {
    if (!node)
        return nullptr;
    anode id = get_identifier(node);
    if (!id)
        return nullptr;
    return IDENTIFIER_POINTER(id);
}

int SymbolTable::compare_name(anode node, const char *name) {
    const char *p = get_symbol_name(node);
    if (!p)
        return 1;
    return strcmp(p, name);
}

void SymbolTable::rebuild_current_scope_index() {
    if (scope_maps_.empty())
        scope_maps_.push_back(std::map<std::string, anode>());
    scope_maps_.back().clear();

    anode boundary = declspace_stack_ ? ANODE_VALUE(declspace_stack_) : nullptr;
    for (anode d = current_declspaces_; d && d != boundary; d = ANODE_CHAIN(d)) {
        anode val = ANODE_VALUE(d);
        const char *name = get_symbol_name(val);
        if (name)
            scope_maps_.back()[std::string(name)] = val;
    }
}
