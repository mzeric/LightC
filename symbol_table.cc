#include "symbol_table.h"

SymbolTable *g_symbol_table = nullptr;

SymbolTable::SymbolTable()
    : current_declspaces_(nullptr), declspace_stack_(nullptr) {}

void SymbolTable::push_scope() {
    declspace_stack_ = anode_cons(NULL, current_declspaces_, declspace_stack_);
}

void SymbolTable::pop_scope() {
    current_declspaces_ = ANODE_VALUE(declspace_stack_);
    declspace_stack_ = ANODE_CHAIN(declspace_stack_);
}

void SymbolTable::declare(anode decl) {
    current_declspaces_ = anode_cons(NULL, decl, current_declspaces_);
}

anode SymbolTable::lookup(const char *name) const {
    for (anode d = current_declspaces_; d; d = ANODE_CHAIN(d)) {
        anode val = ANODE_VALUE(d);
        if (!val) continue;
        if (compare_name(val, name) == 0)
            return val;
    }
    return nullptr;
}

anode SymbolTable::lookup_current(const char *name) const {
    for (anode d = current_declspaces_; d; d = ANODE_CHAIN(d)) {
        anode val = ANODE_VALUE(d);
        if (!val) break;
        if (compare_name(val, name) == 0)
            return val;
    }
    return nullptr;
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
    return ANODE_CHECK(node, IDENTIFIER_NODE);
}

int SymbolTable::compare_name(anode node, const char *name) {
    char *p = IDENTIFIER_POINTER(get_identifier(node));
    return strcmp(p, name);
}
