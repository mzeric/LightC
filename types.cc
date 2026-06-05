#include "types.h"
#include <sstream>
#include <algorithm>

// Global type context instance
lightc::TypeContext *g_type_ctx = nullptr;

namespace lightc {

// ── Type predicates ──────────────────────────────────────────────────

bool Type::is_unsigned_integer() const {
    if (kind_ != TypeKind::INTEGER) return false;
    return static_cast<const IntegerType*>(this)->is_unsigned();
}

bool Type::is_union() const {
    if (kind_ != TypeKind::STRUCT) return false;
    return static_cast<const StructType*>(this)->is_union();
}

bool Type::is_struct() const {
    if (kind_ != TypeKind::STRUCT) return false;
    return !static_cast<const StructType*>(this)->is_union();
}

bool Type::is_signed_integer() const {
    if (kind_ != TypeKind::INTEGER) return false;
    return !static_cast<const IntegerType*>(this)->is_unsigned();
}

// ── IntegerType ──────────────────────────────────────────────────────

std::string IntegerType::to_string() const {
    if (is_unsigned_) {
        switch (width_) {
            case 8:  return "unsigned char";
            case 16: return "unsigned short";
            case 32: return "unsigned int";
            case 64: return "unsigned long";
        }
    } else {
        switch (width_) {
            case 8:  return "char";
            case 16: return "short";
            case 32: return "int";
            case 64: return "long";
        }
    }
    return (is_unsigned_ ? "u" : "") + std::string("i") + std::to_string(width_);
}

// ── FloatType ────────────────────────────────────────────────────────

std::string FloatType::to_string() const {
    return (width_ == 64) ? "double" : "float";
}

// ── PointerType ──────────────────────────────────────────────────────

std::string PointerType::to_string() const {
    return pointee_->to_string() + " *";
}

// ── ArrayType ────────────────────────────────────────────────────────

int ArrayType::size() const {
    if (length_ < 0) return 0;  // incomplete
    return element_->size() * length_;
}

std::string ArrayType::to_string() const {
    if (length_ >= 0)
        return element_->to_string() + "[" + std::to_string(length_) + "]";
    return element_->to_string() + "[]";
}

// ── FunctionType ─────────────────────────────────────────────────────

std::string FunctionType::to_string() const {
    std::ostringstream os;
    os << return_type_->to_string() << " (";
    for (size_t i = 0; i < param_types_.size(); ++i) {
        if (i > 0) os << ", ";
        os << param_types_[i]->to_string();
    }
    if (is_variadic_) {
        if (!param_types_.empty()) os << ", ";
        os << "...";
    }
    os << ")";
    return os.str();
}

// ── StructType ───────────────────────────────────────────────────────

void StructType::set_body(std::vector<FieldDecl> fields, bool packed) {
    fields_ = std::move(fields);
    is_packed_ = packed;
    layout();
    layout_done_ = true;
}

const FieldDecl* StructType::find_field(const std::string &name) const {
    for (auto &f : fields_) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

int StructType::field_index(const std::string &name) const {
    for (int i = 0; i < (int)fields_.size(); ++i) {
        if (fields_[i].name == name) return i;
    }
    return -1;
}

int StructType::size() const {
    return cached_size_;
}

int StructType::align() const {
    return cached_align_;
}

void StructType::layout() {
    if (is_union_) {
        layout_union();
    } else {
        layout_struct();
    }
}

void StructType::layout_struct() {
    int offset = 0;
    int max_align = 1;
    int cur_bit_offset = 0;    // current bit position within current storage unit
    int cur_storage_bits = 0;  // size of current storage unit in bits
    int cur_unit_start = 0;    // byte offset of current storage unit start

    // Flush the current bitfield group: advance offset past the used bytes
    auto flush_bitfield = [&]() {
        if (cur_bit_offset > 0) {
            // Advance by the number of bytes actually used by bitfields
            // from the unit start
            int used_bytes = (cur_bit_offset + 7) / 8;
            offset = cur_unit_start + used_bytes;
            cur_bit_offset = 0;
            cur_storage_bits = 0;
        }
    };

    for (auto &field : fields_) {
        if (!field.type || !field.type->is_complete()) continue;

        if (field.bit_width == 0 && field.bit_offset == 0) {
            // Anonymous zero-width bitfield: force flush to next storage unit boundary
            flush_bitfield();
            // Align to the storage-unit boundary for this bitfield's declared
            // type. GCC still applies this zero-width boundary under
            // #pragma pack(1); packing only lowers the aggregate alignment.
            if (field.type) {
                int align = field.type->align();
                offset = (offset + align - 1) & ~(align - 1);
            }
            continue;
        }

        if (field.bit_width > 0) {
            // Bitfield: pack into storage units (or as a continuous bit-stream
            // for packed structs, where bitfields freely cross byte boundaries).
            int storage_size = field.type->size();
            if (storage_size <= 0) storage_size = 4;
            int storage_bits = storage_size * 8;
            int field_align = is_packed_ ? 1 : field.type->align();
            if (field_align > max_align) max_align = field_align;

            if (is_packed_) {
                // Packed: pack as a bit-stream from offset 0, no storage-unit
                // boundary, no alignment. Treat cur_unit_start as a virtual
                // origin so the existing flush/bit-offset accounting still works.
                if (cur_storage_bits == 0) {
                    // Start a new packed run at the current byte cursor.
                    cur_unit_start = offset;
                    cur_bit_offset = 0;
                    cur_storage_bits = -1; // sentinel for "packed run open"
                }
                field.offset = cur_unit_start + (cur_bit_offset / 8);
                field.bit_offset = cur_bit_offset & 7;
                cur_bit_offset += field.bit_width;
            } else if (cur_storage_bits > 0 && cur_storage_bits == storage_bits
                       && cur_bit_offset + field.bit_width <= storage_bits) {
                // Fits: pack into current unit
                field.offset = cur_unit_start;
                field.bit_offset = cur_bit_offset;
                cur_bit_offset += field.bit_width;
            } else {
                // Doesn't fit or first bitfield: start new storage unit
                flush_bitfield();
                // The storage unit must be naturally aligned. Find the
                // start of the aligned storage unit containing current offset.
                int unit_start = offset & ~(field_align - 1);
                int bits_used = (offset - unit_start) * 8;
                if (bits_used + field.bit_width > storage_bits) {
                    // Doesn't fit in current unit, advance to next aligned unit
                    unit_start = (offset + field_align - 1) & ~(field_align - 1);
                    bits_used = 0;
                }
                field.offset = unit_start;
                field.bit_offset = bits_used;
                cur_unit_start = unit_start;
                cur_bit_offset = bits_used + field.bit_width;
                cur_storage_bits = storage_bits;
            }
        } else {
            // Non-bitfield: flush any pending bitfield storage
            flush_bitfield();

            int field_align = is_packed_ ? 1 : field.type->align();
            if (field_align > max_align) max_align = field_align;

            offset = (offset + field_align - 1) & ~(field_align - 1);
            field.offset = offset;
            offset += field.type->size();
        }
    }

    // Flush final bitfield storage
    flush_bitfield();

    // Pad to alignment
    offset = (offset + max_align - 1) & ~(max_align - 1);

    cached_size_ = offset;
    cached_align_ = max_align;
}

void StructType::layout_union() {
    int max_size = 0;
    int max_align = 1;

    for (auto &field : fields_) {
        if (!field.type || !field.type->is_complete()) continue;

        field.offset = 0;
        int field_size = field.type->size();
        int field_align = is_packed_ ? 1 : field.type->align();

        if (field_size > max_size) max_size = field_size;
        if (field_align > max_align) max_align = field_align;
    }

    cached_size_ = max_size;
    cached_align_ = max_align;
}

std::string StructType::to_string() const {
    if (name_.empty()) {
        std::ostringstream os;
        os << (is_union_ ? "union" : "struct") << " { ";
        for (auto &f : fields_) {
            os << f.type->to_string() << " " << f.name << "; ";
        }
        os << "}";
        return os.str();
    }
    return (is_union_ ? "union " : "struct ") + name_;
}

// ── EnumType ─────────────────────────────────────────────────────────

int EnumType::find_value(const std::string &name) const {
    for (auto &v : values_) {
        if (v.name == name) return (int)v.value;
    }
    return -1;
}

std::string EnumType::to_string() const {
    if (name_.empty()) {
        std::ostringstream os;
        os << "enum { ";
        for (size_t i = 0; i < values_.size(); ++i) {
            if (i > 0) os << ", ";
            os << values_[i].name << "=" << values_[i].value;
        }
        os << " }";
        return os.str();
    }
    return "enum " + name_;
}

// ── TypeContext ───────────────────────────────────────────────────────

TypeContext::TypeContext() {
    void_ty     = new VoidType();
    char_ty     = new IntegerType(8, false);
    short_ty    = new IntegerType(16, false);
    int_ty      = new IntegerType(32, false);
    long_ty     = new IntegerType(64, false);
    uchar_ty    = new IntegerType(8, true);
    ushort_ty   = new IntegerType(16, true);
    uint_ty     = new IntegerType(32, true);
    ulong_ty    = new IntegerType(64, true);
    bool_ty     = new IntegerType(1, false);
    size_t_ty   = new IntegerType(64, true);
    float_ty    = new FloatType(32);
    double_ty   = new FloatType(64);
}

const PointerType* TypeContext::get_pointer_type(const Type *pointee) {
    auto it = pointer_cache_.find(pointee);
    if (it != pointer_cache_.end()) return it->second.get();
    auto *p = new PointerType(pointee);
    pointer_cache_[pointee].reset(p);
    return p;
}

const ArrayType* TypeContext::get_array_type(const Type *element, int length) {
    auto key = std::make_pair(element, length);
    auto it = array_cache_.find(key);
    if (it != array_cache_.end()) return it->second.get();
    auto *a = new ArrayType(element, length);
    array_cache_[key].reset(a);
    return a;
}

const FunctionType* TypeContext::get_function_type(const Type *ret,
                                                   std::vector<const Type*> params,
                                                   bool varargs) {
    // Linear search through cached functions (typically few)
    for (auto &f : func_cache_) {
        if (f->return_type() != ret) continue;
        if (f->is_variadic() != varargs) continue;
        if (f->param_types().size() != params.size()) continue;
        bool match = true;
        for (size_t i = 0; i < params.size(); ++i) {
            if (f->param_types()[i] != params[i]) { match = false; break; }
        }
        if (match) return f.get();
    }
    auto *f = new FunctionType(ret, std::move(params), varargs);
    func_cache_.emplace_back(f);
    return f;
}

const StructType* TypeContext::get_struct_type(const std::string &name, bool is_union) {
    std::string key = name;
    if (key.empty()) {
        // Anonymous struct/union: generate unique key to avoid collisions
        key = "$anon_" + std::to_string(anon_struct_counter_++);
    }
    auto cache_key = std::make_pair(key, is_union);
    auto it = struct_cache_.find(cache_key);
    if (it != struct_cache_.end()) return it->second.get();
    auto *s = new StructType(name.empty() ? key : name, is_union);
    struct_cache_[cache_key].reset(s);
    return s;
}

const EnumType* TypeContext::get_enum_type(const std::string &name) {
    auto it = enum_cache_.find(name);
    if (it != enum_cache_.end()) return it->second.get();
    auto *e = new EnumType(name, int_ty);
    enum_cache_[name].reset(e);
    return e;
}

// ── Type queries ─────────────────────────────────────────────────────

bool TypeContext::types_equal(const Type *a, const Type *b) {
    if (a == b) return true;  // same pointer (interned)
    if (!a || !b) return false;
    if (a->kind() != b->kind()) return false;

    switch (a->kind()) {
    case TypeKind::VOID:
        return true;
    case TypeKind::INTEGER: {
        auto *ia = static_cast<const IntegerType*>(a);
        auto *ib = static_cast<const IntegerType*>(b);
        return ia->width() == ib->width() && ia->is_unsigned() == ib->is_unsigned();
    }
    case TypeKind::FLOAT: {
        auto *fa = static_cast<const FloatType*>(a);
        auto *fb = static_cast<const FloatType*>(b);
        return fa->width() == fb->width();
    }
    case TypeKind::POINTER: {
        auto *pa = static_cast<const PointerType*>(a);
        auto *pb = static_cast<const PointerType*>(b);
        return types_equal(pa->pointee(), pb->pointee());
    }
    case TypeKind::ARRAY: {
        auto *aa = static_cast<const ArrayType*>(a);
        auto *ab = static_cast<const ArrayType*>(b);
        return aa->length() == ab->length() &&
               types_equal(aa->element(), ab->element());
    }
    case TypeKind::FUNCTION: {
        auto *fa = static_cast<const FunctionType*>(a);
        auto *fb = static_cast<const FunctionType*>(b);
        if (!types_equal(fa->return_type(), fb->return_type())) return false;
        if (fa->is_variadic() != fb->is_variadic()) return false;
        if (fa->param_types().size() != fb->param_types().size()) return false;
        for (size_t i = 0; i < fa->param_types().size(); ++i) {
            if (!types_equal(fa->param_types()[i], fb->param_types()[i]))
                return false;
        }
        return true;
    }
    case TypeKind::STRUCT:
        return a == b;  // structs are identity-compared
    case TypeKind::ENUM:
        return a == b;  // enums are identity-compared
    }
    return false;
}

bool TypeContext::is_scalar_convertible(const Type *from, const Type *to) {
    if (!from || !to) return false;
    if (types_equal(from, to)) return true;

    // Arithmetic conversions: integer promotions, integer <-> float, float <-> float.
    if (from->is_arithmetic() && to->is_arithmetic()) return true;

    // Pointer <-> integer (implicit in C, warning in modern C++)
    if (from->is_pointer() && to->is_integer()) return true;
    if (from->is_integer() && to->is_pointer()) return true;

    // Pointer to pointer — C allows implicit conversion between all pointer types
    if (from->is_pointer() && to->is_pointer()) return true;

    // Array -> pointer decay
    if (from->is_array() && to->is_pointer()) {
        auto *arr = static_cast<const ArrayType*>(from);
        auto *ptr = static_cast<const PointerType*>(to);
        return types_equal(arr->element(), ptr->pointee());
    }

    return false;
}

bool TypeContext::is_assignment_convertible(const Type *from, const Type *to) {
    if (!from || !to) return false;
    if (is_scalar_convertible(from, to)) return true;

    // GCC extension: union ↔ scalar (csmith treats single-field unions as scalars)
    // Also allow same-sized struct/union ↔ struct/union
    if (from->is_aggregate() && to->is_scalar() && from->is_union()) return true;
    if (from->is_scalar() && to->is_aggregate() && to->is_union()) return true;
    // Struct/union ↔ struct/union: allow only if same kind and same size
    if (from->is_aggregate() && to->is_aggregate()) {
        if (from == to) return true;  // same type identity
        if (from->size() == to->size()) return true;
    }

    return false;
}

bool TypeContext::is_return_convertible(const Type *from, const Type *to) {
    return is_assignment_convertible(from, to);
}

bool TypeContext::is_argument_convertible(const Type *from, const Type *to) {
    return is_assignment_convertible(from, to);
}

bool TypeContext::is_convertible(const Type *from, const Type *to) {
    return is_assignment_convertible(from, to);
}

const Type* TypeContext::integer_promotion(const Type *t) const {
    if (!t->is_integer()) return t;
    auto *it = static_cast<const IntegerType*>(t);
    // Types smaller than int are promoted to int
    if (it->width() < 32) return int_ty;
    return t;
}

const Type* TypeContext::usual_arithmetic_conversion(const Type *a, const Type *b) const {
    // Both must be arithmetic
    if (!a->is_arithmetic() || !b->is_arithmetic()) return nullptr;

    // If either is double, result is double
    if (a->is_float() && static_cast<const FloatType*>(a)->width() == 64) return double_ty;
    if (b->is_float() && static_cast<const FloatType*>(b)->width() == 64) return double_ty;

    // If either is float, result is float
    if (a->is_float()) return float_ty;
    if (b->is_float()) return float_ty;

    // Integer promotion first
    a = integer_promotion(a);
    b = integer_promotion(b);

    auto *ia = static_cast<const IntegerType*>(a);
    auto *ib = static_cast<const IntegerType*>(b);

    // If same type, done
    if (types_equal(a, b)) return a;

    // Both signed or both unsigned: smaller → larger
    if (ia->is_unsigned() == ib->is_unsigned()) {
        return ia->width() >= ib->width() ? a : b;
    }

    // Mixed signedness: unsigned wins if it's >= in width
    const IntegerType *signed_ty = ia->is_unsigned() ? ib : ia;
    const IntegerType *unsigned_ty = ia->is_unsigned() ? ia : ib;
    if (unsigned_ty->width() >= signed_ty->width()) return unsigned_ty;

    // If signed can represent all unsigned values, use signed
    // (e.g., unsigned int + long → long on LP64)
    return signed_ty;
}

// ── va_list type (x86-64 SysV) ───────────────────────────────────────

const StructType* TypeContext::get_va_list_type() {
    static const StructType *cached = nullptr;
    if (cached) return cached;

    // va_list is a struct with 4 fields:
    //   unsigned int gp_offset;      (offset 0, 4 bytes)
    //   unsigned int fp_offset;      (offset 4, 4 bytes)
    //   void *overflow_arg_area;     (offset 8, 8 bytes)
    //   void *reg_save_area;         (offset 16, 8 bytes)
    // Total: 24 bytes, align 8

    const StructType *st = get_struct_type("__va_list_tag");
    // set_body is non-const, but we own this struct
    StructType *s = const_cast<StructType*>(st);
    if (!s->is_complete()) {
        std::vector<FieldDecl> fields;
        fields.emplace_back("gp_offset", uint_ty);
        fields.emplace_back("fp_offset", uint_ty);
        fields.emplace_back("overflow_arg_area", get_pointer_type(void_ty));
        fields.emplace_back("reg_save_area", get_pointer_type(void_ty));
        s->set_body(std::move(fields));
    }
    cached = s;
    return cached;
}

} // namespace lightc
