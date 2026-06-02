struct Item {
    short a;
    int b;
    short c;
    int d;
};

static long pick(struct Item item) {
    return item.a + item.b + item.c + item.d;
}

int main() {
    struct Item items[3] = {
        {-1, 0x10203040, -5, 0x11223344},
        {7, 0x55667788, 9, 0x01020304},
        {11, 13, 17, 19},
    };

    if (items[1].a != 7 || items[1].b != 0x55667788)
        return 1;
    if (items[1].c != 9 || items[1].d != 0x01020304)
        return 2;
    if (pick(items[1]) != 0x55667788L + 0x01020304L + 16)
        return 3;
    if (pick(items[2]) != 60)
        return 4;
    return 0;
}
