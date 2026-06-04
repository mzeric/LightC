struct D { double x; };

int check_struct_double(struct D d);

int main(void) {
    struct D d = { 1.5 };
    double clobber = 2.5;
    return check_struct_double(d) + (int)clobber - 2;
}
