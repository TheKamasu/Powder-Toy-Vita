/* Хост-тесты v35: компьютер 2x2 (пресет SIM_PRESET_COMP).
 * Кнопки нажимаются искрой по колонкам GOLD (SET) / IRON (RESET),
 * произведение читается по температурам ламп P3..P0.
 * Сборка: gcc -O2 -std=gnu11 -I. -Itests/vitastub -o /tmp/simtest30 tests/simtest30.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static const int cxb[4] = { 170, 370, 570, 770 };   /* биты A1 A0 B1 B0 (как в пресете) */
static const int lampx[4] = { 170, 370, 570, 770 }; /* центры плашек P3 P2 P1 P0 */
static void press(int bit, int set)
{
    int x = cxb[bit] + (set ? -49 : 49); /* искра у нижнего края пластины */
    sim_cell_t *sk = &sim_grid_mut()[178 * SIM_WIDTH + x];
    sk->type = PT_SPRK; sk->life = 6; sk->ctype = PT_NONE; sk->vx = sk->vy = 0;
}
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static int read_product(void)
{
    int v = 0, i;
    for (i = 0; i < 4; i++)
        if (sim_debug_temp(lampx[i], 433) > 3000) v |= (1 << (3 - i));
    return v;
}
static void set_bits(int a, int b)
{
    press(0, (a >> 1) & 1); press(1, a & 1);
    press(2, (b >> 1) & 1); press(3, b & 1);
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int a, b, v;

    sim_preset(SIM_PRESET_COMP);
    steps(400);
    v = read_product();
    printf("  load: product=%d (expect 0)\n", v);
    CHECK("comp_loads_zero", v == 0);

    for (a = 0; a < 4; a++)
        for (b = 0; b < 4; b++) {
            char nm[64];
            set_bits(a, b);
            steps(800);
            v = read_product();
            snprintf(nm, sizeof nm, "comp_%dx%d", a, b);
            if (v != a * b)
                printf("  %d*%d: got %d expect %d (lamps t=%d %d %d %d)\n", a, b, v, a * b,
                       sim_debug_temp(170, 433), sim_debug_temp(370, 433),
                       sim_debug_temp(570, 433), sim_debug_temp(770, 433));
            CHECK(nm, v == a * b);
        }

    /* защёлки держат состояние долго без новых нажатий */
    set_bits(3, 3);
    steps(3000);
    v = read_product();
    printf("  soak 3x3 after 3000 frames: product=%d\n", v);
    CHECK("comp_latches_hold", v == 9);

    printf("simtest30: %d/%d passed, %d fails\n", total - fails, total, fails);
    return fails != 0;
}
