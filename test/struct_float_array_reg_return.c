struct AF2 { float a[2]; };

struct AF2 make_float_array(void) {
    struct AF2 p = { { 1.5f, 3.5f } };
    return p;
}
