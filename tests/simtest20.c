/* Хост-тесты v27: поршень PSTN с шатуном и коленвалом.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user/tests/vitastub -I/home/user -o /tmp/simtest20 tests/simtest20.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void rect(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static int extreme_x(int t, int x0, int x1, int y0, int y1, int wantmin)
{
    int best = wantmin ? 100000 : -1, x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            if (at(x, y) == t) { if (wantmin && x < best) best = x; if (!wantmin && x > best) best = x; }
    return best;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

/* Закрытый паровой карман слева от поршня: стены сверху/снизу/сзади. */
static void steam_pocket(int py0, int py1)
{
    rect(280, py0 - 10, 299, py0 - 1, PT_WL_WALL);   /* потолок */
    rect(280, py1 + 1, 299, py1 + 10, PT_WL_WALL);   /* пол кармана */
    rect(280, py0, 287, py1, PT_WL_WALL);            /* задняя стенка */
    rect(288, py0, 299, py1, PT_WTRV);               /* пар */
}

int main(void)
{
    /* --- Блочный поршень кистью: пар сзади + место впереди -> коленвал --- */
    sim_init();
    rect(100, 400, 800, 407, PT_WL_WALL);            /* пол сцены */
    steam_pocket(300, 309);
    rect(300, 300, 309, 309, PT_PSTN);               /* поршень 10x10 */
    { int i, mn = 100000, mx = -1, built = 0;
      for (i = 0; i < 800; i += 50) {
          steps(50);
          if (count_type(PT_DMND) >= 1) built = 1;
          { int a = extreme_x(PT_PSTN, 290, 400, 290, 325, 1);
            int b = extreme_x(PT_PSTN, 290, 400, 290, 325, 0);
            if (a > 0) { if (a < mn) mn = a; if (b > mx) mx = b; } }
      }
      printf("  brush crank: dmnd=%d metlFrame=%d pistonSwing=%d..%d\n",
             count_type(PT_DMND), count_in(PT_METL, 310, 281, 380, 335), mn, mx);
      CHECK("brush_piston_builds_crank", built && count_type(PT_DMND) >= 1);
      CHECK("brush_piston_has_wheel", count_in(PT_METL, 310, 281, 380, 335) > 30);
      CHECK("brush_piston_cycles", mx - mn >= 26); }

    /* --- Большой поршень 20x20 без места впереди едет целиком --- */
    sim_init();
    rect(100, 400, 800, 407, PT_WL_WALL);
    steam_pocket(300, 319);
    rect(300, 300, 319, 319, PT_PSTN);               /* поршень 20x20 */
    rect(330, 290, 339, 330, PT_WL_WALL);            /* стена вплотную: ходу коленвала не хватает */
    { int n0 = count_in(PT_PSTN, 290, 290, 360, 330);
      steps(200);
      int mn = extreme_x(PT_PSTN, 290, 360, 290, 330, 1);
      int mx = extreme_x(PT_PSTN, 290, 360, 290, 330, 0);
      int n1 = count_in(PT_PSTN, 290, 290, 360, 330);
      printf("  big piston: n %d->%d x %d..%d dmnd=%d\n", n0, n1, mn, mx, count_type(PT_DMND));
      CHECK("big_brush_piston_moves_wholly", n1 == n0 && mn > 300 && mx <= 329);
      CHECK("big_brush_piston_no_crank", count_type(PT_DMND) == 0); }

    /* --- Тонкий шток коленвала не получает (старое поведение) --- */
    sim_init();
    rect(299, 285, 299, 302, PT_WL_WALL); rect(301, 285, 301, 302, PT_WL_WALL);
    rect(295, 302, 305, 302, PT_WL_WALL);
    put(300, 301, PT_LAVA); put(300, 300, PT_WATR); put(300, 299, PT_WATR);
    put(300, 296, PT_PSTN); put(300, 297, PT_PSTN); put(300, 298, PT_PSTN);
    { int top0 = 296, i, top = 296;
      for (i = 0; i < 300; i++) {
          sim_step();
          for (top = 0; top < SIM_HEIGHT; top++)
              if (at(300, top) == PT_PSTN) break;
          if (top < top0) top0 = top;
      }
      printf("  thin rod top=%d dmnd=%d\n", top0, count_type(PT_DMND));
      CHECK("thin_rod_still_pushed", top0 < 296);
      CHECK("thin_rod_no_crank", count_type(PT_DMND) == 0); }

    /* --- Поршень на полу: коленвал строится у самой земли (v28) --- */
    sim_init();
    rect(100, 400, 800, 407, PT_WL_WALL);
    rect(280, 380, 299, 389, PT_WL_WALL);
    rect(280, 390, 287, 399, PT_WL_WALL);
    rect(288, 390, 299, 399, PT_WTRV);
    rect(300, 390, 309, 399, PT_PSTN);
    { int mn = 100000, mx = -1, i;
      for (i = 0; i < 800; i += 50) {
          int a, b;
          steps(50);
          a = extreme_x(PT_PSTN, 280, 340, 385, 405, 1);
          b = extreme_x(PT_PSTN, 280, 340, 385, 405, 0);
          if (a > 0) { if (a < mn) mn = a; if (b > mx) mx = b; }
      }
      printf("  floor crank: dmnd=%d pistonSwing=%d..%d\n", count_type(PT_DMND), mn, mx);
      CHECK("floor_piston_builds_crank", count_type(PT_DMND) >= 1);
      CHECK("floor_piston_cycles", mx - mn >= 24); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
