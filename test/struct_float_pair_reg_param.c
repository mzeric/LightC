struct F2 { float a; float b; };

int check_float_pair(struct F2 p);

int main(void) {
    struct F2 p = { 1.5f, 3.5f };
    return check_float_pair(p);
}
