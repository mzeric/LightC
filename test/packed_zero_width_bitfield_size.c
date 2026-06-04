#pragma pack(push)
#pragma pack(1)
struct S0 {
    unsigned f0 : 25;
    unsigned char f1;
    signed f2 : 4;
    signed : 0;
};
#pragma pack(pop)

struct S0 g = {3320, 0xB8, 3};

int main(void) {
    unsigned char *p = (unsigned char *)&g;
    if (sizeof(g) != 8)
        return 1;
    if (g.f0 != 3320)
        return 2;
    if (g.f1 != 0xB8)
        return 3;
    if (g.f2 != 3)
        return 4;
    if (p[6] != 0 || p[7] != 0)
        return 5;
    return 0;
}
