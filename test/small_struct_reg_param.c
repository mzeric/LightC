#pragma pack(push)
#pragma pack(1)
struct S2 {
    volatile unsigned int f0;
    volatile unsigned short f1;
};
#pragma pack(pop)

static int check(struct S2 value) {
    if (sizeof(struct S2) != 6)
        return 1;
    if (value.f0 != 0x93412788U)
        return 2;
    if (value.f1 != 0x74EAU)
        return 3;
    return 0;
}

int main(void) {
    struct S2 value = { 0x93412788U, 0x74EAU };
    return check(value);
}
