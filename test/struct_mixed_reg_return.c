struct M { int i; double d; };

struct M make_mixed(void) {
    struct M m = { 7, 1.5 };
    double clobber = 2.5;
    (void)clobber;
    return m;
}
