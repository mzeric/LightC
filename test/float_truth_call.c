float fadd(float a, float b)
{
    return a + b;
}

double dadd(double a, double b)
{
    return a + b;
}

int main(void)
{
    int acc = 0;

    if (!fadd(1.0f, -1.0f))
        acc = acc + 1;
    if (fadd(1.0f, 0.0f) && dadd(2.0, 0.0))
        acc = acc + 2;
    if (fadd(0.0f, 0.0f) || dadd(0.0, 0.0))
        acc = acc + 4;
    if (fadd(2.0f, -2.0f))
        acc = acc + 8;

    if (acc == 3)
        return 0;
    return acc;
}
