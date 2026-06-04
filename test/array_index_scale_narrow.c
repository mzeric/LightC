static int g_arr[2][8][4];
static volatile signed char g_i = 1;
static volatile signed char g_j = 0;
static volatile short g_k = 0;

int main(void) {
    g_arr[g_i][g_j][g_k] = 0x12345678;
    return g_arr[1][0][0] == 0x12345678 ? 0 : 1;
}
