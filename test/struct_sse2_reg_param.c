struct P { double a; double b; };

int check_pair(struct P p);

int main(void) {
    struct P p = { 1.5, 3.5 };
    double clobber = 2.5;
    return check_pair(p) + (int)clobber - 2;
}
