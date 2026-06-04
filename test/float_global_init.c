float g[2] = { -0x9.6p+1, -0x9.6p+1 };

int main(void) {
    unsigned int *bits = (unsigned int *)&g[0];
    if (bits[0] != 0xC1960000U)
        return 1;
    if (bits[1] != 0xC1960000U)
        return 2;
    return 0;
}
