struct S {
    unsigned f : 7;
};

static int g = -3;
static struct S s = {5};

int main(void)
{
    return (g < s.f) ? 0 : 1;
}
