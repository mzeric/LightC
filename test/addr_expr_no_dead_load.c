int g_addr_expr_no_dead_load = 7;
int *pg_addr_expr_no_dead_load;

int main(void)
{
    int local = 3;
    int *pl = &local;
    pg_addr_expr_no_dead_load = &g_addr_expr_no_dead_load;
    return (pg_addr_expr_no_dead_load != &g_addr_expr_no_dead_load) || (pl == 0);
}
