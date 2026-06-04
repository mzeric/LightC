#pragma pack(push)
#pragma pack(1)
struct S2 {
    volatile unsigned int f0;
    volatile unsigned short f1;
};
#pragma pack(pop)

static struct S2 g = { 0x93412788U, 0x74EAU };
static struct S2 *gp = &g;

static struct S2 ret_from_ptr(void) {
    return *gp;
}

int main(void) {
    struct S2 out = ret_from_ptr();
    if (sizeof(struct S2) != 6)
        return 1;
    if (out.f0 != 0x93412788U)
        return 2;
    if (out.f1 != 0x74EAU)
        return 3;
    return 0;
}
