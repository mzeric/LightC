struct Pair {
    int x;
    int y;
};

int main(void)
{
    struct Pair p[2] = {{1, 2}, {3, 4}};
    if (p[0].x != 1 || p[0].y != 2)
        return 1;
    if (p[1].x != 3 || p[1].y != 4)
        return 2;
    return 0;
}
