struct AF2 { float a[2]; };

int check_float_array(struct AF2 p);

int main(void) {
    struct AF2 p = { { 1.5f, 3.5f } };
    return check_float_array(p);
}
