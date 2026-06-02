typedef unsigned long uint64_t;

struct S {
    uint64_t f0;
    int : 0;
    unsigned f1 : 7;
    int f2;
};

int main() {
    struct S s = {0x59D2C9FDBBE093A5UL, 0, -4};

    if (s.f0 != 0x59D2C9FDBBE093A5UL)
        return 1;
    if (s.f1 != 0)
        return 2;
    if (s.f2 != -4)
        return 3;
    return 0;
}
