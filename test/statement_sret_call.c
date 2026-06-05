struct Big { long a; long b; long c; };

int canary = 12345;

struct Big gcc_make_big(int *unused);

int main(void) {
    gcc_make_big(&canary);
    return canary == 12345 ? 0 : 91;
}
