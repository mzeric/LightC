struct S {
    signed f : 20;
};

static struct S g = { 0 };

int main(void)
{
    int result = (g.f = 0x6C933AF3L);
    if (g.f != 0x33AF3)
        return 1;
    if (result != 0x33AF3)
        return 2;
    return 0;
}
