float sink;

int main(void) {
    float value = 3.5f;
    float *ptr = &sink;
    *ptr = value;
    value = *ptr;
    sink = value;
    return 0;
}
