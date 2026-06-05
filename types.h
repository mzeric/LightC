#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <cassert>
#include <cstdint>

namespace lightc {

// ── Forward declarations ─────────────────────────────────────────────

class TypeContext;
struct FieldDecl;

// ── Type Kind ────────────────────────────────────────────────────────

enum class TypeKind {
    VOID,
    INTEGER,
    FLOAT,
    POINTER,
    ARRAY,
    FUNCTION,
    STRUCT,
    ENUM,
};

// ── Type Base ────────────────────────────────────────────────────────

class Type {
public:
    virtual ~Type() = default;

    TypeKind kind() const { return kind_; }

    // Core queries
    virtual int size() const = 0;
    virtual int align() const = 0;
    virtual bool is_complete() const { return true; }
    virtual std::string to_string() const = 0;

    // Type predicates
    bool is_void() const     { return kind_ == TypeKind::VOID; }
    bool is_integer() const  { return kind_ == TypeKind::INTEGER; }
    bool is_float() const    { return kind_ == TypeKind::FLOAT; }
    bool is_pointer() const  { return kind_ == TypeKind::POINTER; }
    bool is_array() const    { return kind_ == TypeKind::ARRAY; }
    bool is_function() const { return kind_ == TypeKind::FUNCTION; }
    bool is_struct() const;     // true only for struct (not union)
    bool is_aggregate() const   { return kind_ == TypeKind::STRUCT; } // struct or union
    bool is_enum() const     { return kind_ == TypeKind::ENUM; }

    bool is_arithmetic() const { return is_integer() || is_float(); }
    bool is_scalar() const     { return is_integer() || is_float() || is_pointer(); }
    bool is_union() const;

    bool is_unsigned_integer() const;
    bool is_signed_integer() const;

protected:
    explicit Type(TypeKind k) : kind_(k) {}
    TypeKind kind_;
};

// ── VoidType ─────────────────────────────────────────────────────────

class VoidType : public Type {
public:
    int size() const override { return 0; }
    int align() const override { return 0; }
    bool is_complete() const override { return false; }
    std::string to_string() const override { return "void"; }
private:
    friend class TypeContext;
    VoidType() : Type(TypeKind::VOID) {}
};

// ── IntegerType ──────────────────────────────────────────────────────

class IntegerType : public Type {
public:
    int width() const { return width_; }
    bool is_unsigned() const { return is_unsigned_; }

    int size() const override { return (width_ + 7) / 8; }
    int align() const override { return size(); }
    std::string to_string() const override;

    bool is_unsigned_integer() const { return is_unsigned_; }
    bool is_signed_integer() const { return !is_unsigned_; }

private:
    friend class TypeContext;
    IntegerType(int w, bool u) : Type(TypeKind::INTEGER), width_(w), is_unsigned_(u) {}
    int width_;       // bit width: 8, 16, 32, 64
    bool is_unsigned_;
};

// ── FloatType ───────────────────────────────────────────────────────

class FloatType : public Type {
public:
    int width() const { return width_; }    // 32 or 64
    bool is_double() const { return width_ == 64; }

    int size() const override { return width_ / 8; }
    int align() const override { return size(); }
    std::string to_string() const override;

private:
    friend class TypeContext;
    FloatType(int w) : Type(TypeKind::FLOAT), width_(w) {}
    int width_;       // 32 (float) or 64 (double)
};

// ── PointerType ──────────────────────────────────────────────────────

class PointerType : public Type {
public:
    const Type* pointee() const { return pointee_; }

    int size() const override { return 8; }   // 64-bit platform
    int align() const override { return 8; }
    std::string to_string() const override;

private:
    friend class TypeContext;
    explicit PointerType(const Type *p) : Type(TypeKind::POINTER), pointee_(p) {}
    const Type *pointee_;
};

// ── ArrayType ────────────────────────────────────────────────────────

class ArrayType : public Type {
public:
    const Type* element() const { return element_; }
    int length() const { return length_; }

    int size() const override;
    int align() const override { return element_->align(); }
    bool is_complete() const override { return length_ >= 0; }
    std::string to_string() const override;

private:
    friend class TypeContext;
    ArrayType(const Type *e, int len)
        : Type(TypeKind::ARRAY), element_(e), length_(len) {}
    const Type *element_;
    int length_;  // -1 = incomplete (int[])
};

// ── FunctionType ─────────────────────────────────────────────────────

class FunctionType : public Type {
public:
    const Type* return_type() const { return return_type_; }
    const std::vector<const Type*>& param_types() const { return param_types_; }
    bool is_variadic() const { return is_variadic_; }
    int num_params() const { return (int)param_types_.size(); }

    int size() const override { return 0; }   // functions have no size
    int align() const override { return 0; }
    std::string to_string() const override;

private:
    friend class TypeContext;
    FunctionType(const Type *ret, std::vector<const Type*> params, bool varargs)
        : Type(TypeKind::FUNCTION), return_type_(ret),
          param_types_(std::move(params)), is_variadic_(varargs) {}
    const Type *return_type_;
    std::vector<const Type*> param_types_;
    bool is_variadic_;
};

// ── FieldDecl ────────────────────────────────────────────────────────

struct FieldDecl {
    std::string name;
    const Type *type;
    int offset;         // byte offset from struct base
    int bit_offset;     // -1 if not a bitfield
    int bit_width;      // -1 if not a bitfield

    FieldDecl() : type(nullptr), offset(0), bit_offset(-1), bit_width(-1) {}
    FieldDecl(std::string n, const Type *t)
        : name(std::move(n)), type(t), offset(0), bit_offset(-1), bit_width(-1) {}
};

// ── StructType ───────────────────────────────────────────────────────

class StructType : public Type {
public:
    const std::string& name() const { return name_; }
    const std::vector<FieldDecl>& fields() const { return fields_; }
    bool is_union() const { return is_union_; }
    bool is_packed() const { return is_packed_; }

    // Set fields and trigger layout calculation
    void set_body(std::vector<FieldDecl> fields, bool packed = false);

    // Field lookup
    const FieldDecl* find_field(const std::string &name) const;
    int field_index(const std::string &name) const;

    int size() const override;
    int align() const override;
    bool is_complete() const override { return layout_done_; }
    std::string to_string() const override;

private:
    friend class TypeContext;
    StructType(const std::string &name, bool is_union)
        : Type(TypeKind::STRUCT), name_(name), is_union_(is_union),
          is_packed_(false), layout_done_(false), cached_size_(0), cached_align_(1) {}

    void layout();
    void layout_struct();
    void layout_union();

    std::string name_;
    std::vector<FieldDecl> fields_;
    bool is_union_;
    bool is_packed_;
    bool layout_done_;
    int cached_size_;
    int cached_align_;
};

// ── EnumType ─────────────────────────────────────────────────────────

struct EnumValue {
    std::string name;
    int64_t value;
};

class EnumType : public Type {
public:
    const std::string& name() const { return name_; }
    const std::vector<EnumValue>& values() const { return values_; }
    const IntegerType* underlying() const { return underlying_; }

    void set_values(std::vector<EnumValue> vals) { values_ = std::move(vals); }
    int find_value(const std::string &name) const;

    int size() const override { return underlying_->size(); }
    int align() const override { return underlying_->align(); }
    std::string to_string() const override;

private:
    friend class TypeContext;
    EnumType(const std::string &name, const IntegerType *underlying)
        : Type(TypeKind::ENUM), name_(name), underlying_(underlying) {}

    std::string name_;
    std::vector<EnumValue> values_;
    const IntegerType *underlying_;
};

// ── TypeContext (factory + cache) ─────────────────────────────────────

class TypeContext {
public:
    TypeContext();

    // Predefined basic types
    const VoidType    *void_ty;
    const IntegerType *char_ty;
    const IntegerType *short_ty;
    const IntegerType *int_ty;
    const IntegerType *long_ty;
    const IntegerType *uchar_ty;
    const IntegerType *ushort_ty;
    const IntegerType *uint_ty;
    const IntegerType *ulong_ty;
    const IntegerType *bool_ty;
    const IntegerType *size_t_ty;
    const FloatType   *float_ty;
    const FloatType   *double_ty;

    // Factory methods (cached, returns same pointer for same type)
    const PointerType*  get_pointer_type(const Type *pointee);
    const ArrayType*    get_array_type(const Type *element, int length);
    const FunctionType* get_function_type(const Type *ret,
                                          std::vector<const Type*> params,
                                          bool varargs = false);
    const StructType*   get_struct_type(const std::string &name, bool is_union = false);  // name="" generates unique anon key
    const EnumType*     get_enum_type(const std::string &name);

    // Convenience
    const Type* pointer_to(const Type *t) { return get_pointer_type(t); }
    const Type* array_of(const Type *t, int n) { return get_array_type(t, n); }

    // va_list support (x86-64 SysV)
    const StructType* get_va_list_type();

    // Type queries
    static bool types_equal(const Type *a, const Type *b);
    static bool is_convertible(const Type *from, const Type *to);
    static bool is_scalar_convertible(const Type *from, const Type *to);
    static bool is_assignment_convertible(const Type *from, const Type *to);
    static bool is_return_convertible(const Type *from, const Type *to);
    static bool is_argument_convertible(const Type *from, const Type *to);
    const Type* usual_arithmetic_conversion(const Type *a, const Type *b) const;
    const Type* integer_promotion(const Type *t) const;

private:
    std::map<const Type*, std::unique_ptr<PointerType>> pointer_cache_;
    std::map<std::pair<const Type*, int>, std::unique_ptr<ArrayType>> array_cache_;
    std::vector<std::unique_ptr<FunctionType>> func_cache_;
    std::map<std::pair<std::string, bool>, std::unique_ptr<StructType>> struct_cache_;
    int anon_struct_counter_ = 0;
    std::map<std::string, std::unique_ptr<EnumType>> enum_cache_;
};

} // namespace lightc

// Global type context (defined in types.cc)
extern lightc::TypeContext *g_type_ctx;
