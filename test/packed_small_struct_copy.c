#pragma pack(push)
#pragma pack(1)
struct Bits {
    volatile unsigned f0 : 4;
    unsigned f1 : 9;
    signed f2 : 7;
};
#pragma pack(pop)

static struct Bits src = {3, 10, 2};
static struct Bits dst = {0, 4, -6};
static struct Bits * volatile srcp = &src;

int main(void) {
    struct Bits *dstp = &dst;
    *dstp = *srcp;
    if (srcp != &src)
        return 1;
    *dstp = *srcp;
    return srcp == &src ? 0 : 2;
}
