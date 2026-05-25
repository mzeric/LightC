#pragma once

#include "types.h"
#include "anode.h"
#include <vector>

// Encapsulates type specifier combination logic for the parser.
// Replaces the static _ts_long_count, _ts_signed, _ts_unsigned, _ts_short variables.
class TypeBuilder {
public:
    explicit TypeBuilder(lightc::TypeContext *ctx) : ctx_(ctx) {}

    // Reset state (call at the start of each declaration)
    void reset();

    // Add type specifiers
    const lightc::Type* add_void();
    const lightc::Type* add_char();
    const lightc::Type* add_short();
    const lightc::Type* add_int();
    const lightc::Type* add_long();
    const lightc::Type* add_float();
    const lightc::Type* add_double();
    const lightc::Type* add_bool();
    const lightc::Type* add_signed();
    const lightc::Type* add_unsigned();

    // Combine two type specifiers (e.g., "unsigned long")
    static const lightc::Type* combine(const lightc::Type *first,
                                        const lightc::Type *second,
                                        lightc::TypeContext *ctx);

    // Struct field collection
    void begin_struct();
    void add_struct_field(const lightc::Type *spec_type, anode declarator_list);
    const std::vector<lightc::FieldDecl>& struct_fields() const { return struct_fields_; }

    // Enum value collection
    void begin_enum();
    void add_enum_value(const char *name, int64_t val);
    void add_enum_value_auto(const char *name);
    const std::vector<lightc::EnumValue>& enum_values() const { return enum_values_; }

private:
    lightc::TypeContext *ctx_;
    int long_count_ = 0;
    bool signed_ = false;
    bool unsigned_ = false;
    bool short_ = false;

    // Struct field collection temporaries
    std::vector<lightc::FieldDecl> struct_fields_;

    // Enum value collection temporaries
    std::vector<lightc::EnumValue> enum_values_;
    int64_t enum_next_value_ = 0;
};

extern TypeBuilder *g_type_builder;
