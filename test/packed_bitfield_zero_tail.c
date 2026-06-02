#pragma pack(push)
#pragma pack(1)
struct PackedBits {
    long f0;
    unsigned f1 : 13;
    unsigned f2 : 16;
    unsigned f3 : 17;
    unsigned f4 : 3;
    unsigned f5 : 21;
    unsigned f6 : 26;
    signed f7 : 1;
};
#pragma pack(pop)

int main() {
    int target = 123;
    int *ptr = &target;
    struct PackedBits bits = {1L, 50, 202, 360, 1, 191, 678, 0};

    if (ptr != &target)
        return 1;
    if (target != 123)
        return 2;
    if (bits.f0 != 1L)
        return 3;
    return 0;
}
