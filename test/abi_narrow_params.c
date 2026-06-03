#pragma pack(push)
#pragma pack(1)
struct NineBytes {
    long a;
    unsigned char b;
};
#pragma pack(pop)

int use_narrow(struct NineBytes x, int y) {
    return (int)(x.a & 7) + x.b + y;
}

int main(void) {
    struct NineBytes x = {8, 3};
    return use_narrow(x, 10) == 13 ? 0 : 1;
}
