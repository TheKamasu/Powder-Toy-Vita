/* Хост-тест параллелизма: sim.c с -D__vita__ + pthread-стабы. Гоняет сцены
 * многократно; зависание = потерянный сигнал семафора, расхождение с
 * однопоточным результатом = гонка. */
#include <stdio.h>
#include "sim.h"
static void acc_range_fn(int lo, int hi, void *ctx) { int *a = (int *)ctx; int i; for (i = lo; i < hi; i++) a[i]++; }
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int cnt(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
int main(void)
{
    int iter, x, y;
    for (iter = 0; iter < 6; iter++) {
        /* поршень на паре (та же сцена, что в simtest17) */
        sim_init();
        for (y = 285; y <= 302; y++) { put(299, y, PT_WL_WALL); put(301, y, PT_WL_WALL); }
        for (x = 295; x <= 305; x++) put(x, 302, PT_WL_WALL);
        put(300, 301, PT_LAVA); put(300, 300, PT_WATR); put(300, 299, PT_WATR);
        put(300, 296, PT_PSTN); put(300, 297, PT_PSTN); put(300, 298, PT_PSTN);
        steps(600);
        { int top = 999; for (y = 0; y <= 302; y++) if (at(300, y) == PT_PSTN) { top = y; break; }
          printf("iter%d piston top=%d pstnTotal=%d\n", iter, top, cnt(PT_PSTN)); }
        /* поршень в середине экрана (полоса воркера + guard) */
        sim_init();
        for (y = 180; y <= 210; y++) { put(479, y, PT_WL_WALL); put(481, y, PT_WL_WALL); }
        for (x = 475; x <= 486; x++) put(x, 210, PT_WL_WALL);
        put(480, 209, PT_LAVA); put(480, 208, PT_WATR); put(480, 207, PT_WATR);
        put(480, 200, PT_PSTN); put(480, 201, PT_PSTN); put(480, 202, PT_PSTN); put(480, 203, PT_PSTN);
        steps(400);
        { int top = 999; for (y = 0; y <= 210; y++) if (at(480, y) == PT_PSTN) { top = y; break; }
          printf("iter%d mid piston top=%d pstnTotal=%d\n", iter, top, cnt(PT_PSTN)); }
        /* лава+взрыв+песок на границах полос */
        sim_init();
        for (x = 440; x <= 520; x++) { put(x, 150, PT_WL_WALL); put(x, 320, PT_WL_WALL); }
        for (y = 150; y <= 320; y++) { put(440, y, PT_WL_WALL); put(520, y, PT_WL_WALL); }
        for (y = 290; y <= 310; y++) for (x = 450; x <= 510; x++) put(x, y, PT_LAVA);
        for (y = 260; y <= 285; y++) for (x = 450; x <= 510; x++) put(x, y, PT_WATR);
        for (y = 180; y <= 200; y++) for (x = 460; x <= 500; x++) put(x, y, PT_GUNP);
        put(480, 201, PT_FIRE);
        steps(300);
        printf("iter%d lavaScene LAVA=%d WATR=%d GUNP=%d SMKE=%d\n", iter, cnt(PT_LAVA), cnt(PT_WATR), cnt(PT_GUNP), cnt(PT_SMKE));
        /* поршень поперёк границы полос физики (y=264) */
        sim_init();
        for (y = 250; y <= 290; y++) { put(479, y, PT_WL_WALL); put(481, y, PT_WL_WALL); }
        for (x = 475; x <= 486; x++) put(x, 290, PT_WL_WALL);
        put(480, 289, PT_LAVA); put(480, 288, PT_WATR); put(480, 287, PT_WATR);
        put(480, 260, PT_PSTN); put(480, 261, PT_PSTN); put(480, 262, PT_PSTN); put(480, 263, PT_PSTN);
        steps(600);
        { int top = 999; for (y = 0; y <= 290; y++) if (at(480, y) == PT_PSTN) { top = y; break; }
          printf("iter%d boundary piston top=%d pstnTotal=%d\n", iter, top, cnt(PT_PSTN)); }
        /* плутоний + нейтрон (проникновение) */
        sim_init();
        for (x = 440; x <= 520; x++) { put(x, 200, PT_WL_WALL); put(x, 300, PT_WL_WALL); }
        for (y = 200; y <= 300; y++) { put(440, y, PT_WL_WALL); put(520, y, PT_WL_WALL); }
        for (y = 230; y <= 270; y++) for (x = 460; x <= 500; x++) put(x, y, PT_PLUT);
        put(480, 225, PT_NEUT);
        steps(1500);
        printf("iter%d plutScene PLUT=%d NEUT=%d\n", iter, cnt(PT_PLUT), cnt(PT_NEUT));
    }
    /* sim_parallel_range: 3 потока (main+w1+w2), непересекающиеся диапазоны */
    { static int acc[540]; int rep, i, bad = 0;
      for (rep = 0; rep < 50; rep++) {
          for (i = 0; i < 540; i++) acc[i] = 0;
          sim_parallel_range(0, 540, acc_range_fn, acc);
          for (i = 0; i < 540; i++) if (acc[i] != 1) bad++;
      }
      printf("parallel_range bad=%d (50 reps)\n", bad); }
    printf("PARSIM_DONE\n");
    return 0;
}
