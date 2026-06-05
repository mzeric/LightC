#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

struct P make_packed_unaligned(void) {
    struct P p = { 7, 1.5 };
    return p;
}
