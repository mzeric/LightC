int main(void)
{
    int a[2][3];
    int *p = &a[1][2];
    *p = 17;
    return a[1][2] != 17;
}
