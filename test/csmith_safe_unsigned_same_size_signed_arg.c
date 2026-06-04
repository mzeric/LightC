typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;

int8_t safe_add_func_int8_t_s_s();
uint8_t safe_mod_func_uint8_t_u_u();

int main(void)
{
    uint16_t v = safe_mod_func_uint8_t_u_u(0xD9U,
                                           safe_add_func_int8_t_s_s(0x85L, 1)) ^ -4L;
    return v == 0xFFAFU ? 0 : 1;
}
