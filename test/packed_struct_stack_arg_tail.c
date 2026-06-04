typedef signed char int8_t;
typedef int int32_t;
typedef long int64_t;
typedef unsigned long uint64_t;

#pragma pack(push)
#pragma pack(1)
struct S0 {
    int32_t f0;
    int8_t f1;
    int64_t f2;
    unsigned f3 : 29;
    uint64_t f4;
    int32_t f5;
};
#pragma pack(pop)

static int check(struct S0 p)
{
    return p.f0 == 0x2AE45661L &&
           p.f1 == 0x44L &&
           p.f2 == -5L &&
           p.f3 == 7562U &&
           p.f4 == 18446744073709551614UL &&
           p.f5 == (int32_t)0x9248E6BAU;
}

int main(void)
{
    struct S0 s = {0x2AE45661L, 0x44L, -5L, 7562U,
                   18446744073709551614UL, (int32_t)0x9248E6BAU};
    return check(s) ? 0 : 1;
}
