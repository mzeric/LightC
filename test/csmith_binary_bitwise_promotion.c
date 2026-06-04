typedef signed char int8_t;
typedef unsigned char uint8_t;

static int8_t ret_schar(long long value) {
    return value;
}

static int take_int(int value) {
    return value == 207 ? 0 : 2;
}

int main(void) {
    uint8_t rhs = 255U;
    --rhs;
    int local = ret_schar(0xDE574131LL) ^ rhs;
    if (local != 207)
        return 1;
    return take_int(ret_schar(0xDE574131LL) ^ rhs);
}
