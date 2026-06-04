int sink;

static int callee(int x)
{
    int a[16];
    a[0] = x + 1;
    a[15] = x + 2;
    sink = a[0] + a[15];
    return sink;
}

int main(void)
{
    return callee(3) != 9;
}
