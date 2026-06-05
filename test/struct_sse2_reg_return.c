struct P { double a; double b; };

struct P make_pair(void) {
    struct P p = { 1.5, 3.5 };
    double clobber = 2.5;
    (void)clobber;
    return p;
}
