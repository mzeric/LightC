struct Small {
    short a;
    unsigned int b;
    int c;
};

struct Small smalls[2] = {{1, 2, 3}, {4, 5, 6}};

#pragma pack(push)
#pragma pack(1)
struct Packed {
    unsigned int a;
    unsigned long b;
    signed char c;
    unsigned long d;
    signed char e;
};
#pragma pack(pop)

struct Packed packeds[2] = {
    {1, 2, 3, 4, 5},
    {6, 7, 8, 9, 10},
};

struct Packed make_packed(void) {
    struct Packed p = {11, 12, 13, 14, 15};
    return p;
}

int main() {
    struct Small s = {7, 8, 9};
    smalls[0] = s;

    if (smalls[1].a != 4)
        return 1;
    if (smalls[1].b != 5)
        return 2;
    if (smalls[1].c != 6)
        return 3;

    packeds[0] = make_packed();

    if (packeds[1].a != 6)
        return 4;
    if (packeds[1].b != 7)
        return 5;
    if (packeds[1].c != 8)
        return 6;
    if (packeds[1].d != 9)
        return 7;
    if (packeds[1].e != 10)
        return 8;
    return 0;
}
