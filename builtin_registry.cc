#include "builtin_registry.h"

#include <cstdlib>
#include <cstring>
#include <vector>

namespace lightc {
namespace {

bool parse_bits(const char *text, const char *suffix, long *bits) {
    char *end = nullptr;
    long parsed = std::strtol(text, &end, 10);
    if (!end || std::strcmp(end, suffix) != 0)
        return false;
    if (parsed != 8 && parsed != 16 && parsed != 32 && parsed != 64)
        return false;
    *bits = parsed;
    return true;
}

const Type *int_type_for_bits(TypeContext *ctx, long bits, bool is_unsigned) {
    if (!ctx) return nullptr;
    switch (bits) {
    case 8:  return is_unsigned ? ctx->uchar_ty : ctx->char_ty;
    case 16: return is_unsigned ? ctx->ushort_ty : ctx->short_ty;
    case 32: return is_unsigned ? ctx->uint_ty : ctx->int_ty;
    case 64: return is_unsigned ? ctx->ulong_ty : ctx->long_ty;
    default: return nullptr;
    }
}

const FunctionType *make_function(TypeContext *ctx, const Type *ret,
                                  std::vector<const Type *> params) {
    if (!ctx || !ret) return nullptr;
    return ctx->get_function_type(ret, std::move(params), false);
}

const FunctionType *fixed_builtin_type(TypeContext *ctx, const char *name) {
    if (std::strcmp(name, "__builtin_bswap16") == 0)
        return make_function(ctx, ctx->ushort_ty, {ctx->ushort_ty});
    if (std::strcmp(name, "__builtin_bswap32") == 0)
        return make_function(ctx, ctx->uint_ty, {ctx->uint_ty});
    if (std::strcmp(name, "__builtin_bswap64") == 0)
        return make_function(ctx, ctx->ulong_ty, {ctx->ulong_ty});

    if (std::strcmp(name, "__builtin_ffs") == 0)
        return make_function(ctx, ctx->int_ty, {ctx->int_ty});
    if (std::strcmp(name, "__builtin_ffsl") == 0 ||
        std::strcmp(name, "__builtin_ffsll") == 0)
        return make_function(ctx, ctx->int_ty, {ctx->long_ty});

    if (std::strcmp(name, "__builtin_popcount") == 0 ||
        std::strcmp(name, "__builtin_parity") == 0 ||
        std::strcmp(name, "__builtin_clz") == 0 ||
        std::strcmp(name, "__builtin_ctz") == 0)
        return make_function(ctx, ctx->int_ty, {ctx->uint_ty});
    if (std::strcmp(name, "__builtin_popcountl") == 0 ||
        std::strcmp(name, "__builtin_popcountll") == 0 ||
        std::strcmp(name, "__builtin_parityl") == 0 ||
        std::strcmp(name, "__builtin_parityll") == 0 ||
        std::strcmp(name, "__builtin_clzl") == 0 ||
        std::strcmp(name, "__builtin_clzll") == 0 ||
        std::strcmp(name, "__builtin_ctzl") == 0 ||
        std::strcmp(name, "__builtin_ctzll") == 0)
        return make_function(ctx, ctx->int_ty, {ctx->ulong_ty});

    if (std::strcmp(name, "__builtin_ia32_crc32qi") == 0)
        return make_function(ctx, ctx->uint_ty, {ctx->uint_ty, ctx->uchar_ty});
    if (std::strcmp(name, "__builtin_abs") == 0)
        return make_function(ctx, ctx->int_ty, {ctx->int_ty});

    return nullptr;
}

const FunctionType *match_unary(TypeContext *ctx, const char *name,
                                const char *prefix, const char *suffix,
                                bool is_unsigned) {
    size_t prefix_len = std::strlen(prefix);
    if (std::strncmp(name, prefix, prefix_len) != 0)
        return nullptr;

    long bits = 0;
    if (!parse_bits(name + prefix_len, suffix, &bits))
        return nullptr;

    const Type *ty = int_type_for_bits(ctx, bits, is_unsigned);
    return make_function(ctx, ty, {ty});
}

const FunctionType *match_binary_same(TypeContext *ctx, const char *name,
                                      const char *prefix, const char *suffix,
                                      bool is_unsigned) {
    size_t prefix_len = std::strlen(prefix);
    if (std::strncmp(name, prefix, prefix_len) != 0)
        return nullptr;

    long bits = 0;
    if (!parse_bits(name + prefix_len, suffix, &bits))
        return nullptr;

    const Type *ty = int_type_for_bits(ctx, bits, is_unsigned);
    return make_function(ctx, ty, {ty, ty});
}

const FunctionType *match_shift(TypeContext *ctx, const char *name,
                                const char *prefix, const char *suffix,
                                bool left_unsigned, bool right_unsigned) {
    size_t prefix_len = std::strlen(prefix);
    if (std::strncmp(name, prefix, prefix_len) != 0)
        return nullptr;

    long bits = 0;
    if (!parse_bits(name + prefix_len, suffix, &bits))
        return nullptr;

    const Type *left = int_type_for_bits(ctx, bits, left_unsigned);
    const Type *right = right_unsigned ? ctx->uint_ty : ctx->int_ty;
    return make_function(ctx, left, {left, right});
}

} // namespace

const FunctionType *BuiltinRegistry::function_type_for_name(TypeContext *ctx,
                                                            const char *name) {
    if (!ctx || !name)
        return nullptr;

    if (const FunctionType *fty = fixed_builtin_type(ctx, name))
        return fty;

    if (const FunctionType *fty = match_unary(ctx, name,
            "safe_unary_minus_func_uint", "_t_u", true))
        return fty;
    if (const FunctionType *fty = match_unary(ctx, name,
            "safe_unary_minus_func_int", "_t_s", false))
        return fty;

    static const char *unsigned_binary_prefixes[] = {
        "safe_add_func_uint",
        "safe_sub_func_uint",
        "safe_mul_func_uint",
        "safe_div_func_uint",
        "safe_mod_func_uint",
    };
    for (const char *prefix : unsigned_binary_prefixes) {
        if (const FunctionType *fty = match_binary_same(ctx, name, prefix,
                "_t_u_u", true))
            return fty;
    }

    static const char *signed_binary_prefixes[] = {
        "safe_add_func_int",
        "safe_sub_func_int",
        "safe_mul_func_int",
        "safe_div_func_int",
        "safe_mod_func_int",
    };
    for (const char *prefix : signed_binary_prefixes) {
        if (const FunctionType *fty = match_binary_same(ctx, name, prefix,
                "_t_s_s", false))
            return fty;
    }

    static const char *unsigned_shift_prefixes[] = {
        "safe_lshift_func_uint",
        "safe_rshift_func_uint",
    };
    for (const char *prefix : unsigned_shift_prefixes) {
        if (const FunctionType *fty = match_shift(ctx, name, prefix,
                "_t_u_u", true, true))
            return fty;
        if (const FunctionType *fty = match_shift(ctx, name, prefix,
                "_t_u_s", true, false))
            return fty;
    }

    static const char *signed_shift_prefixes[] = {
        "safe_lshift_func_int",
        "safe_rshift_func_int",
    };
    for (const char *prefix : signed_shift_prefixes) {
        if (const FunctionType *fty = match_shift(ctx, name, prefix,
                "_t_s_u", false, true))
            return fty;
        if (const FunctionType *fty = match_shift(ctx, name, prefix,
                "_t_s_s", false, false))
            return fty;
    }

    return nullptr;
}

} // namespace lightc
