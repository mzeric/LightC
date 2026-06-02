struct Pair {
    int a;
    int b;
};

int main() {
    int *p = &(int){3};
    struct Pair *s = &(struct Pair){4, 5};
    int second = (int[]){7, 8, 9}[1];

    if (*p != 3)
        return 1;
    if (s->a != 4 || s->b != 5)
        return 2;
    if (((struct Pair){1, 2}.b) != 2)
        return 3;
    if (second != 8)
        return 4;
    return 0;
}
