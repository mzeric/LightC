static int pick(int i)
{
    int a[4] = {1, 2, 3, 4};
    return a[i & 3];
}

int main(void)
{
    return pick(2) != 3;
}
