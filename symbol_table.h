#pragma once

#include "anode.h"
#include "types.h"
#include <map>
#include <string>
#include <vector>

// Encapsulates scope management and symbol lookup for the parser.
// Replaces the global current_declspaces / declspace_stack / push_namespace / pop_namespace.
class SymbolTable {
public:
    SymbolTable();

    // Scope management
    void push_scope();
    void pop_scope();

    // Declaration management
    void declare(anode decl);
    anode lookup(const char *name) const;
    anode lookup_current(const char *name) const;

    // Typedef support
    void register_typedef(const char *name, const lightc::Type *ty);
    bool is_typedef_name(const char *name) const;
    const lightc::Type* lookup_typedef(const char *name) const;

    // Access the current decl context (for AST node storage)
    anode current_context() const { return current_declspaces_; }
    void set_context(anode ctx);

    // Typedef flag (set during declaration parsing)
    bool is_typedef() const { return is_typedef_; }
    void set_typedef(bool v) { is_typedef_ = v; }

    // Extern flag (set during declaration parsing)
    bool is_extern() const { return is_extern_; }
    void set_extern(bool v) { is_extern_ = v; }

    // Static flag
    bool is_static() const { return is_static_; }
    void set_static(bool v) { is_static_ = v; }

private:
    anode current_declspaces_;
    anode declspace_stack_;
    std::vector<std::map<std::string, anode>> scope_maps_;

    std::map<std::string, const lightc::Type*> typedef_map_;
    bool is_typedef_ = false;
    bool is_extern_ = false;
    bool is_static_ = false;

    // Helper: get identifier from a decl or identifier node
    static anode get_identifier(anode node);
    static const char *get_symbol_name(anode node);
    static int compare_name(anode node, const char *name);
    void rebuild_current_scope_index();
};

// Global symbol table instance (replaces global variables)
extern SymbolTable *g_symbol_table;
