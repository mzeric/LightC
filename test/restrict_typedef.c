typedef void (*fp)(void);

fp restrict baz;

int main() {
    return baz != 0;
}
