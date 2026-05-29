#include "type_builder.h"
#include "anode.h"

TypeBuilder *g_type_builder = nullptr;

void TypeBuilder::reset() {
    long_count_ = 0;
    signed_ = false;
    unsigned_ = false;
    short_ = false;
}

const lightc::Type* TypeBuilder::add_void() {
    return ctx_->void_ty;
}

const lightc::Type* TypeBuilder::add_char() {
    return unsigned_ ? ctx_->uchar_ty : ctx_->char_ty;
}

const lightc::Type* TypeBuilder::add_short() {
    short_ = true;
    return unsigned_ ? ctx_->ushort_ty : ctx_->short_ty;
}

const lightc::Type* TypeBuilder::add_int() {
    if (short_)
        return unsigned_ ? ctx_->ushort_ty : ctx_->short_ty;
    if (long_count_ >= 1)
        return unsigned_ ? ctx_->ulong_ty : ctx_->long_ty;
    return unsigned_ ? ctx_->uint_ty : ctx_->int_ty;
}

const lightc::Type* TypeBuilder::add_long() {
    long_count_++;
    return unsigned_ ? ctx_->ulong_ty : ctx_->long_ty;
}

const lightc::Type* TypeBuilder::add_float() {
    return ctx_->float_ty;
}

const lightc::Type* TypeBuilder::add_double() {
    return ctx_->double_ty;
}

const lightc::Type* TypeBuilder::add_bool() {
    return ctx_->bool_ty;
}

const lightc::Type* TypeBuilder::add_signed() {
    signed_ = true;
    return ctx_->int_ty;
}

const lightc::Type* TypeBuilder::add_unsigned() {
    unsigned_ = true;
    return ctx_->uint_ty;
}

const lightc::Type* TypeBuilder::combine(const lightc::Type *first,
                                          const lightc::Type *second,
                                          lightc::TypeContext *ctx) {
    if (!first) return second;
    if (!second) return first;

    if (first->is_integer() && second->is_integer()) {
        auto *fi = static_cast<const lightc::IntegerType*>(first);
        auto *ri = static_cast<const lightc::IntegerType*>(second);
        if (fi->width() == 64 && !fi->is_unsigned() &&
            ri->width() == 64 && !ri->is_unsigned()) {
            return first; // long + long = long
        }
        if (fi->is_unsigned() && ri->width() == 64 && !ri->is_unsigned()) {
            return ctx->ulong_ty; // unsigned + long = unsigned long
        }
    }
    return second;
}

void TypeBuilder::begin_struct() {
    struct_fields_.clear();
}

void TypeBuilder::add_struct_field(const lightc::Type *spec_type, anode declarator_list) {
    anode t;
    for (t = declarator_list; t; t = ANODE_CHAIN(t)) {
        anode d = (anode_code(t) == ANODE_LIST) ? ANODE_VALUE(t) : t;
        if (!d) continue;
        lightc::FieldDecl fd;
        int bw = 0;
        if (ANODE_CODE(d) == DECL_STMT) d = ANODE_OPERAND(d, 0);
        anode_decl *decl = nullptr;
        if (d && ANODE_CODE(d) == VAR_DECL) {
            decl = (anode_decl*)d;
            bw = decl->bitfield_width;
        }
        if (ANODE_CODE(d) == IDENTIFIER_NODE)
            fd.name = IDENTIFIER_POINTER(d);
        else if (((anode_decl*)d)->name)
            fd.name = IDENTIFIER_POINTER(((anode_decl*)d)->name);
        else
            fd.name = "";

        // Build the actual field type considering array dimensions and pointer depth
        const lightc::Type *field_type = spec_type;
        if (decl) {
            // Apply pointer indirections
            for (int p = 0; p < decl->pointer_depth; p++)
                field_type = g_type_ctx->get_pointer_type(field_type);
            // Apply array dimension (if any)
            if (decl->array_length > 0)
                field_type = g_type_ctx->get_array_type(field_type, decl->array_length);
            else if (decl->array_length == -1)
                field_type = g_type_ctx->get_array_type(field_type, 0);  // incomplete
        }
        fd.type = field_type;
        fd.offset = 0;
        if (bw > 0) {
            fd.bit_width = bw;
            fd.bit_offset = 0;
        } else if (bw == 0 && decl && decl->bit_field_flag) {
            // Anonymous zero-width bitfield — forces alignment
            fd.bit_width = 0;
            fd.bit_offset = 0;
        }
        if (fd.type)
            struct_fields_.push_back(fd);
    }
}

void TypeBuilder::begin_enum() {
    enum_values_.clear();
    enum_next_value_ = 0;
}

void TypeBuilder::add_enum_value(const char *name, int64_t val) {
    lightc::EnumValue ev;
    ev.name = name;
    ev.value = val;
    enum_values_.push_back(ev);
    enum_next_value_ = val + 1;
}

void TypeBuilder::add_enum_value_auto(const char *name) {
    add_enum_value(name, enum_next_value_);
}
