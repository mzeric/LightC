struct F2 { float a; float b; };

struct F2 make_float_pair(void) {
    struct F2 p = { 1.5f, 3.5f };
    return p;
}
