static unsigned long long
safe_sub_func_uint64_t_u_u(unsigned long long ui1, unsigned long long ui2)
{
    return ui1 - ui2;
}

static unsigned int
safe_add_func_uint32_t_u_u(unsigned int ui1, unsigned int ui2)
{
    return ui1 + ui2;
}

static unsigned long long
safe_add_func_uint64_t_u_u(unsigned long long ui1, unsigned long long ui2)
{
    return ui1 + ui2;
}

static unsigned short
safe_mul_func_uint16_t_u_u(unsigned short ui1, unsigned short ui2)
{
    return ((unsigned int)ui1) * ((unsigned int)ui2);
}

static unsigned int
safe_mod_func_uint32_t_u_u(unsigned int ui1, unsigned int ui2)
{
    return ui2 == 0U ? ui1 : ui1 % ui2;
}

static unsigned long long
safe_unary_minus_func_uint64_t_u(unsigned long long ui)
{
    return -ui;
}

static unsigned char
safe_div_func_uint8_t_u_u(unsigned char ui1, unsigned char ui2)
{
    return ui2 == 0U ? ui1 : ui1 / ui2;
}

static unsigned short
safe_rshift_func_uint16_t_u_u(unsigned short left, unsigned int right)
{
    return right >= 32U ? left : left >> right;
}

static unsigned char
safe_rshift_func_uint8_t_u_s(unsigned char left, int right)
{
    return right < 0 || right >= 32 ? left : left >> right;
}

static unsigned char
safe_lshift_func_uint8_t_u_u(unsigned char left, unsigned int right)
{
    return right >= 32U || left > (255U >> right) ? left : left << right;
}

static unsigned short
safe_lshift_func_uint16_t_u_s(unsigned short left, int right)
{
    return right < 0 || right >= 32 || left > (65535U >> right) ? left : left << right;
}

static int
safe_add_func_int32_t_s_s(int si1, int si2)
{
    return ((si1 > 0) && (si2 > 0) && (si1 > (2147483647 - si2))) ||
           ((si1 < 0) && (si2 < 0) && (si1 < ((-2147483647 - 1) - si2))) ? si1 : si1 + si2;
}

static long long
safe_sub_func_int64_t_s_s(long long si1, long long si2)
{
    return ((si1 ^ si2) & (((si1 ^ ((si1 ^ si2) & (~9223372036854775807LL))) - si2) ^ si2)) < 0 ? si1 : si1 - si2;
}

static long long
safe_add_func_int64_t_s_s(long long si1, long long si2)
{
    return ((si1 > 0) && (si2 > 0) && (si1 > (9223372036854775807LL - si2))) ||
           ((si1 < 0) && (si2 < 0) && (si1 < ((-9223372036854775807LL - 1) - si2))) ? si1 : si1 + si2;
}

static int
safe_mul_func_int32_t_s_s(int si1, int si2)
{
    return ((si1 > 0) && (si2 > 0) && (si1 > (2147483647 / si2))) ||
           ((si1 > 0) && (si2 <= 0) && (si2 < ((-2147483647 - 1) / si1))) ||
           ((si1 <= 0) && (si2 > 0) && (si1 < ((-2147483647 - 1) / si2))) ||
           ((si1 <= 0) && (si2 <= 0) && (si1 != 0) && (si2 < (2147483647 / si1))) ? si1 : si1 * si2;
}

static int
safe_div_func_int32_t_s_s(int si1, int si2)
{
    return (si2 == 0 || (si1 == (-2147483647 - 1) && si2 == -1)) ? si1 : si1 / si2;
}

static short
safe_mod_func_int16_t_s_s(short si1, short si2)
{
    return (si2 == 0 || (si1 == (-32767 - 1) && si2 == -1)) ? si1 : si1 % si2;
}

static signed char
safe_lshift_func_int8_t_s_u(signed char left, unsigned int right)
{
    return left < 0 || right >= 32U || left > (127 >> right) ? left : left << right;
}

static short
safe_rshift_func_int16_t_s_s(short left, int right)
{
    return left < 0 || right < 0 || right >= 32 ? left : left >> right;
}

static int
safe_unary_minus_func_int32_t_s(int si)
{
    return si == (-2147483647 - 1) ? si : -si;
}

int main(void)
{
    unsigned long long a = safe_sub_func_uint64_t_u_u(6ULL, 7ULL);
    unsigned int b = safe_add_func_uint32_t_u_u(0xffffffffU, 2U);
    unsigned short c = safe_mul_func_uint16_t_u_u(0xffffU, 2U);
    unsigned int d = safe_mod_func_uint32_t_u_u(7U, 0U);
    unsigned long long e = safe_unary_minus_func_uint64_t_u(1ULL);
    unsigned char f = safe_div_func_uint8_t_u_u(9U, 0U);
    unsigned short g = safe_rshift_func_uint16_t_u_u(0x8000U, 40U);
    unsigned char h = safe_rshift_func_uint8_t_u_s(0x80U, -1);
    unsigned char i = safe_lshift_func_uint8_t_u_u(0x80U, 1U);
    unsigned short j = safe_lshift_func_uint16_t_u_s(3U, 4);
    int k = safe_add_func_int32_t_s_s(2147483647, 1);
    long long l = safe_sub_func_int64_t_s_s((-9223372036854775807LL - 1), 1LL);
    int m = safe_mul_func_int32_t_s_s(2147483647, 2);
    int n = safe_div_func_int32_t_s_s((-2147483647 - 1), -1);
    short o = safe_mod_func_int16_t_s_s((short)-32768, (short)-1);
    signed char p = safe_lshift_func_int8_t_s_u((signed char)-2, 1U);
    short q = safe_rshift_func_int16_t_s_s((short)-2, 1);
    int r = safe_unary_minus_func_int32_t_s((-2147483647 - 1));
    long long s = safe_add_func_int64_t_s_s((int)-1, (signed char)1);
    unsigned long long t = safe_add_func_uint64_t_u_u((unsigned int)0xffffffffU, 1ULL);

    if (a != 0xffffffffffffffffULL)
        return 1;
    if (b != 1U)
        return 2;
    if (c != 0xfffeU)
        return 3;
    if (safe_mul_func_uint16_t_u_u(0xffffU, 2U) != 0xfffeU)
        return 4;
    if (d != 7U)
        return 5;
    if (e != 0xffffffffffffffffULL)
        return 6;
    if (f != 9U)
        return 7;
    if (g != 0x8000U)
        return 8;
    if (h != 0x80U)
        return 9;
    if (i != 0x80U)
        return 10;
    if (j != 48U)
        return 11;
    if (k != 2147483647)
        return 12;
    if (l != (-9223372036854775807LL - 1))
        return 13;
    if (m != 2147483647)
        return 14;
    if (n != (-2147483647 - 1))
        return 15;
    if (o != (short)-32768)
        return 16;
    if (p != (signed char)-2)
        return 17;
    if (q != (short)-2)
        return 18;
    if (r != (-2147483647 - 1))
        return 19;
    if (s != 0LL)
        return 20;
    if (t != 0x100000000ULL)
        return 21;
    return 0;
}
