int main(void) {
    int r = 0;

    r += __builtin_ffs(0U);
    r += __builtin_ffs(16U);
    r += __builtin_ffsl(8UL);
    r += __builtin_ffsll(1ULL << 33);

    r += __builtin_popcount(0xF0F0U);
    r += __builtin_popcountl(0xF0F0F0F0UL);
    r += __builtin_popcountll(0xF00000000000000FULL);

    r += __builtin_parity(0x7U);
    r += __builtin_parityl(0x3UL);
    r += __builtin_parityll(0x8000000000000001ULL);

    r += (__builtin_ia32_crc32qi(0U, 0U) != 0);

    return r == 76 ? 0 : r;
}
