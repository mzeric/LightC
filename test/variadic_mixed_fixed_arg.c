struct M { int i; double d; };

int read_after_mixed(struct M m, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, m);
    int x = __builtin_va_arg(ap, int);
    double y = __builtin_va_arg(ap, double);
    __builtin_va_end(ap);
    return m.i + (int)m.d + x + (int)y;
}

int main(void) {
    struct M m;
    m.i = 1;
    m.d = 2.0;
    return read_after_mixed(m, 5, 7.0) - 15;
}
