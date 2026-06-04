static int g = -1;
static int *p = &g;

int main(void) {
    (*p) ^= 1;
    return g == -2 ? 0 : 1;
}
