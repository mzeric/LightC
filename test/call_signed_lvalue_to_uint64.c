typedef unsigned long uint64_t;

static int g = -1;
static int *p = &g;

static int check3(int a, int b, uint64_t x) {
    (void)a;
    (void)b;
    return x == (uint64_t)-1L ? 0 : 1;
}

int main(void) {
    return check3(0, 0, *p);
}
