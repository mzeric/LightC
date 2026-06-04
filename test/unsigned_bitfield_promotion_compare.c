struct S {
    unsigned f0 : 20;
};

static struct S g = { 165U };

int main(void) {
    int minus_one = -1;
    if (((g.f0), g.f0) < minus_one)
        return 1;
    return 0;
}
