/* Хост-тесты v32: полноценное давление (стены держат pv), искра->H2,
 * винтовка (пуля по стволу, пробитие), свободный порох взрывается,
 * пресеты ICE (ДВС работает, генератор светит лампу) и RIFLE (сама стреляет),
 * STEAM после блокировки pv не сломался.
 * Сборка: gcc -O2 -std=gnu11 -I. -Itests/vitastub -o /tmp/simtest27 tests/simtest27.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int x0, int y0, int x1, int y1, int t) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void box(int x0, int y0, int x1, int y1) { int x, y; for (x = x0; x <= x1; x++) { put(x, y0, PT_WL_WALL); put(x, y1, PT_WL_WALL); } for (y = y0; y <= y1; y++) { put(x0, y, PT_WL_WALL); put(x1, y, PT_WL_WALL); } }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
/* быстрый нейтрон в полосе строк y0..y1: возвращает макс. x (для vx>0) или -1 */
static int fast_neut_maxx(int y0, int y1, int vxmin)
{
    int best = -1, x, y;
    for (y = y0; y <= y1; y++)
        for (x = 0; x < SIM_WIDTH; x++) {
            sim_cell_t *c = &sim_grid_mut()[y * SIM_WIDTH + x];
            if (c->type == PT_NEUT && c->vx >= vxmin && x > best)
                best = x;
        }
    return best;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i, ok;

    /* --- v32 давление: стена держит перепад pv (контроль: без стены pv течёт) --- */
    sim_init();
    fill(480, 120, 480, 260, PT_WL_WALL); /* высокая стена */
    sim_debug_set_pv(460, 190, 3000);
    steps(30);
    { int pl = sim_debug_pv(460, 190), pr = sim_debug_pv(505, 190);
      printf("  pv wall: left=%d right=%d\n", pl, pr);
      CHECK("pv_blocked_by_wall", pr == 0 && pl > 0); }
    sim_init(); /* без стены pv обязан дотечь направо (проба в 4 блоках) */
    sim_debug_set_pv(460, 190, 3000);
    steps(30);
    { int pr2 = sim_debug_pv(478, 190);
      printf("  pv open: near_right=%d\n", pr2);
      CHECK("pv_flows_open", pr2 > 0); }

    /* --- v32: искра поджигает водород (SPRK вплотную к H2 в тесной камере) --- */
    sim_init();
    fill(458, 235, 482, 235, PT_WL_WALL);   /* крыша: водороду некуда всплывать */
    fill(458, 243, 482, 243, PT_WL_WALL);
    fill(460, 236, 480, 242, PT_H2);
    put(481, 239, PT_SPRK); mut(481, 239)->life = 10;
    ok = 0; for (i = 0; i < 30 && !ok; i++) { sim_step(); if (count_type(PT_FIRE) > 0) ok = 1; }
    printf("  h2 spark: fire=%d\n", count_type(PT_FIRE));
    CHECK("h2_spark_ignites", ok);

    /* --- v32 винтовка: ручной ствол, пуля пробивает дерево --- */
    sim_init();
    fill(420, 320, 500, 323, PT_WL_WALL);            /* пол */
    fill(399, 300, 399, 303, PT_METL);               /* задняя стенка патронника */
    fill(399, 300, 404, 300, PT_METL);
    fill(399, 303, 404, 303, PT_METL);
    fill(404, 300, 439, 300, PT_METL);               /* верх ствола */
    fill(404, 303, 439, 303, PT_METL);               /* низ ствола */
    fill(400, 301, 403, 302, PT_GUNP);               /* порох (канал: y301..302) */
    fill(440, 295, 443, 308, PT_WOOD);               /* мишень */
    mut(400, 301)->life = 2;                         /* фитиль */
    { int seen = -1, wood0 = count_in(440, 295, 443, 308, PT_WOOD);
      for (i = 0; i < 40; i++) {
          int mx;
          sim_step();
          mx = fast_neut_maxx(301, 302, 90);
          if (mx > seen) seen = mx;
      }
      printf("  rifle manual: bullet_maxx=%d wood %d->%d gunp_left=%d\n",
             seen, wood0, count_in(440, 295, 443, 308, PT_WOOD),
             count_in(399, 300, 404, 303, PT_GUNP));
      CHECK("rifle_bullet_fired", seen >= 430);
      CHECK("rifle_powder_eaten", count_in(400, 301, 403, 302, PT_GUNP) == 0);
      CHECK("rifle_pierces_wood", count_in(440, 295, 443, 308, PT_WOOD) < wood0); }

    /* --- v32: свободный порох по-прежнему взрывается --- */
    sim_init();
    fill(440, 320, 520, 323, PT_WL_WALL);
    fill(470, 315, 474, 319, PT_GUNP);
    put(472, 314, PT_FIRE);
    { int pvmax = 0;
      for (i = 0; i < 60; i++) {
          int p;
          sim_step();
          p = sim_debug_pv(472, 317);
          if (p > pvmax) pvmax = p;
      }
      printf("  loose gunp: left=%d pvmax=%d\n", count_type(PT_GUNP), pvmax);
      CHECK("loose_gunp_explodes", count_type(PT_GUNP) == 0 && pvmax > 80); }

    /* --- v32 пресет RIFLE: стреляет сама пуля летит по стволу --- */
    sim_preset(SIM_PRESET_RIFLE);
    { int seen = -1;
      for (i = 0; i < 600; i++) {
          int mx;
          sim_step();
          mx = fast_neut_maxx(329, 330, 90);
          if (mx > seen) seen = mx;
      }
      printf("  rifle preset: bullet_maxx=%d glas_left=%d brec_left=%d\n", seen,
             count_in(414, 320, 418, 341, PT_GLAS), count_in(422, 308, 431, 341, PT_BREC));
      CHECK("rifle_preset_fires", seen > 400);
      CHECK("rifle_preset_targets_hit",
            count_in(414, 320, 418, 341, PT_GLAS) < 110 &&
            count_in(422, 308, 431, 341, PT_BREC) < 220); }

    /* --- v32 пресет ICE: ДВС работает - вспышки давления и свет лампы --- */
    sim_preset(SIM_PRESET_ICE);
    { int pvmax = 0, tmax = 0;
      for (i = 0; i < 1500; i++) {
          int p, t;
          sim_step();
          p = sim_debug_pv(295, 250);
          if (p > pvmax) pvmax = p;
          t = sim_debug_temp(449, 250);
          if (t > tmax) tmax = t;
      }
      printf("  ice preset: chamber_pv_max=%d lamp_temp_max=%d\n", pvmax, tmax);
      CHECK("ice_combustion_pv", pvmax > 150);
      CHECK("ice_generator_lamp", tmax > 1500); }

    /* --- регресс: STEAM после блокировки pv всё ещё работает --- */
    sim_preset(SIM_PRESET_STEAM);
    { int tmax = 0;
      for (i = 0; i < 800; i++) {
          int t;
          sim_step();
          t = sim_debug_temp(579, 196);
          if (t > tmax) tmax = t;
      }
      printf("  steam after v32: lamp_temp_max=%d\n", tmax);
      CHECK("steam_still_runs", tmax > 1500); }

    printf("simtest27: %d/%d passed, %d fails\n", total - fails, total, fails);
    return fails != 0;
}
