static int f(int x)
{
    return x * 3 + 1;
}

int main(void)
{
    int a = 17;
    int b = 23;
    int c = 31;
    return (a + b + c + f(5)) != 87;
}
