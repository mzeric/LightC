static unsigned short
safe_add_func_uint16_t_u_u(unsigned short ui1, unsigned short ui2)
{
    return ((unsigned int)ui1) + ((unsigned int)ui2);
}

int main(void)
{
    int g = -26;
    int count = 0;
    for (; g != 19; g = safe_add_func_uint16_t_u_u(g, 3)) {
        if (++count > 20)
            return 1;
    }
    return count != 15;
}
