int main() {
    int x = 10;
    int *p;
    p = &x;
    *p = 42;
    return x;
}
