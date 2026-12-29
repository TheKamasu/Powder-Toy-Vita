/* Хост-тесты v33: плавка металла телом (изотермичность, без точечного прогара),
 * искры на маховике не плодятся (призрачный металл не накапливается).
 * Сборка: gcc -O2 -std=gnu11 -I. -Itests/vitastub -o /tmp/simtest28 tests/simtest28.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_in(int x0, int y0, int x1, int y1, int t) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static void temp_range(int x0, int y0, int x1, int y1, int *mn, int *mx)
{
    int x, y, a = 30000, b = -30000;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            int tt = sim_debug_temp(x, y);
            if (tt < a) a = tt;
            if (tt > b) b = tt;
        }
    *mn = a; *mx = b;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i, mn, mx;

    /* --- v33: огонь прогревает металлическое тело целиком (изотермичность) --- */
    sim_init();
    fill(460, 250, 499, 257, PT_METL); /* пластина 40x8 */
    fill(460, 258, 499, 258, PT_FIRE);
    sim_step();
    temp_range(460, 250, 499, 257, &mn, &mx);
    printf("  metal isothermal after 1 frame: min=%d max=%d\n", mn, mx);
    CHECK("metal_isothermal", mx - mn <= 2 && mx > 500);

    /* --- v33: нет точечного прогара, пока тело не прогрелось до плавки --- */
    for (i = 0; i < 9; i++) { fill(460, 258, 499, 258, PT_FIRE); sim_step(); }
    printf("  after 10 frames: lava=%d metl=%d\n",
           count_in(460, 250, 499, 257, PT_LAVA), count_in(460, 250, 499, 257, PT_METL));
    CHECK("metal_no_point_melt", count_in(460, 250, 499, 257, PT_LAVA) == 0);

    /* --- v33: при равномерной температуре плавки тело плавится целиком --- */
    for (i = 0; i < 15; i++) { fill(460, 258, 499, 258, PT_FIRE); sim_step(); }
    printf("  after 25 frames: lava=%d metl=%d\n",
           count_in(460, 250, 499, 257, PT_LAVA), count_in(460, 250, 499, 257, PT_METL));
    CHECK("metal_wholesale_melt", count_in(460, 250, 499, 257, PT_METL) == 0 &&
          count_in(460, 250, 499, 257, PT_LAVA) >= 300);

    /* --- v33: одиночная клетка металла плавится по своей температуре --- */
    sim_init();
    put(480, 250, PT_METL);
    sim_debug_set_temp(480, 250, 12000);
    sim_step(); /* расплавилась в лаву (дальше лава стечёт вниз - это нормально) */
    CHECK("single_metal_melts", at(480, 250) == PT_LAVA);

    /* --- v33: искры на маховике ICE не плодятся, призрачный металл не копится --- */
    sim_preset(SIM_PRESET_ICE);
    { int sprk_max = 0, tmax = 0;
      for (i = 0; i < 1200; i++) {
          int s;
          sim_step();
          s = count_in(396, 216, 464, 284, PT_SPRK);
          if (s > sprk_max) sprk_max = s;
          { int t = sim_debug_temp(449, 250); if (t > tmax) tmax = t; }
      }
      printf("  ice wheel: sprk_max=%d metl_box=%d lamp=%d\n", sprk_max,
             count_in(396, 216, 464, 284, PT_METL), tmax);
      CHECK("ice_wheel_no_spark_dup", sprk_max <= 60 &&
            count_in(396, 216, 464, 284, PT_METL) <= 430);
      CHECK("ice_still_runs", tmax > 1500); }

    /* --- v33/v38: большая паровая машина - та же проверка маховика --- */
    sim_preset(SIM_PRESET_STEAM);
    { int sprk_max = 0, tmax = 0, metl_start, metl_end;
      metl_start = count_in(512, 148, 608, 244, PT_METL);
      for (i = 0; i < 1200; i++) {
          int s;
          sim_step();
          s = count_in(512, 148, 608, 244, PT_SPRK);
          if (s > sprk_max) sprk_max = s;
          { int t = sim_debug_temp(579, 196); if (t > tmax) tmax = t; }
      }
      metl_end = count_in(512, 148, 608, 244, PT_METL);
      printf("  steam wheel: sprk_max=%d lamp=%d metl %d->%d\n", sprk_max, tmax, metl_start, metl_end);
      /* v38: маховик больше не подъедает чужой металл (стенки цилиндра,
       * патрубок), поэтому искропроводящих клеток в зоне больше и пик
       * искр чуть выше - порог 60 -> 80. Главный признак призрачного
       * металла (баг v33) - неограниченный рост METL. В этой сцене металл
       * в зоне легитимно колеблется (лава/пар дают и берут металл):
       * замеренный рост ~+55, баг v33 копил сотни - порог +80. */
      CHECK("steam_wheel_no_spark_dup", sprk_max <= 80);
      CHECK("steam_wheel_no_ghost_metal", metl_end <= metl_start + 80);
      CHECK("steam_still_runs33", tmax > 1500); }

    printf("simtest28: %d/%d passed, %d fails\n", total - fails, total, fails);
    return fails != 0;
}
