struct D { double x; };

struct D make_struct_double(void) {
    struct D d = { 1.5 };
    double clobber = 2.5;
    (void)clobber;
    return d;
}
