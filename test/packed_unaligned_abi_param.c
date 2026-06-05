#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

int check_packed_unaligned(struct P p);

int main(void) {
    struct P p = { 7, 1.5 };
    return check_packed_unaligned(p);
}
