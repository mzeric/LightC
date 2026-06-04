typedef unsigned long uint64_t;
typedef unsigned int uint32_t;
typedef unsigned char uint8_t;
typedef int int32_t;
typedef long int64_t;

static uint64_t g_15 = 18446744073709551610UL;
static uint32_t g_20 = 0;
static volatile uint32_t g_23 = 0x2DB8E964UL;

uint64_t safe_sub_func_uint64_t_u_u();
int32_t safe_sub_func_int32_t_s_s();
int64_t safe_unary_minus_func_int64_t_s();

int main(void) {
    uint64_t *p15 = &g_15;
    uint32_t *p20 = &g_20;
    uint8_t l_9 = 0xED;
    uint64_t got = safe_sub_func_uint64_t_u_u(
        safe_sub_func_int32_t_s_s(((--(*p15)) == ((void*)0 == p15)), l_9),
        safe_unary_minus_func_int64_t_s(((++(*p20)) <= g_23)));
    return got == (uint64_t)-236L ? 0 : 1;
}
