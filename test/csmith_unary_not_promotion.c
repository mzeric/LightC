// Reduced from csmith seed 1311 with:
// --concise --max-funcs 3 --max-block-depth 3 --max-expr-complexity 4
#include "csmith.h"

static long __undefined;

union U0 {
   unsigned f0 : 14;
   volatile int16_t f1;
};

static const int16_t g_15 = 0x4727L;
static uint64_t g_17 = 0UL;
static int32_t g_20[4][3] = {{0xF5954E3FL,0xD65F4E26L,0xF5954E3FL},{0xF5954E3FL,0xD65F4E26L,0xF5954E3FL},{0xF5954E3FL,0xD65F4E26L,0xF5954E3FL},{0xF5954E3FL,0xD65F4E26L,0xF5954E3FL}};
static uint32_t g_23 = 8UL;
static int32_t *g_27 = &g_20[1][1];
static int32_t **g_26 = &g_27;
static uint64_t g_29 = 0xCB8F1FE3D2F55126LL;
static union U0 g_31 = {4294967287UL};

static union U0 func_1(void);
static int16_t func_5(uint32_t p_6, int16_t p_7);
static const uint32_t func_12(uint64_t p_13, uint32_t p_14);

static union U0 func_1(void)
{
    uint8_t l_11 = 247UL;
    uint64_t *l_16 = &g_17;
    uint8_t l_18 = 1UL;
    uint32_t *l_22 = &g_23;
    uint8_t *l_28 = (void*)0;
    int32_t l_30 = (-9L);
    l_30 = (safe_unary_minus_func_uint8_t_u((g_29 = (safe_mul_func_int16_t_s_s(func_5(((safe_sub_func_int16_t_s_s((((*l_22) = (~((l_11 , func_12((g_15 , (((((*l_16) = l_11) || l_18) , g_15) , 18446744073709551613UL)), g_15)) , l_11))) > l_11), 0x4677L)) & l_11), g_20[1][0]), l_11)))));
    return g_31;
}

static int16_t func_5(uint32_t p_6, int16_t p_7)
{
    int32_t *l_25[3];
    int32_t **l_24 = &l_25[2];
    int i;
    for (i = 0; i < 3; i++)
        l_25[i] = &g_20[2][1];
    g_26 = l_24;
    return p_6;
}

static const uint32_t func_12(uint64_t p_13, uint32_t p_14)
{
    int32_t *l_19[2];
    int32_t **l_21 = &l_19[0];
    int i;
    for (i = 0; i < 2; i++)
        l_19[i] = &g_20[1][1];
    (*l_21) = l_19[0];
    return g_20[1][0];
}

int main(void)
{
    func_1();
    if (g_23 != 4294967048U)
        return 1;
    if (g_29 != 32110UL)
        return 2;
    if (g_17 != 247UL)
        return 3;
    return 0;
}
