struct M { int i; double d; };

int check_mixed(struct M m);

int main(void) {
    struct M m = { 7, 1.5 };
    double clobber = 2.5;
    return check_mixed(m) + (int)clobber - 2;
}
