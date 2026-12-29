/* Хост-тесты v28: генератор GENR, логические вентили, кисти квадрат/линия.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user/tests/vitastub -I/home/user -o /tmp/simtest21 tests/simtest21.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static int count_type(int t) { return count_in(t, 0, 0, SIM_WIDTH - 1, SIM_HEIGHT - 1); }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

/* Вентиль в (100,100), выходы: север (100,99) и юг (100,101) - провод;
 * NOT смотрит на восток (101,100). Входы гоним напрямую искрами. */
static void spark_in(int x, int y)
{
    sim_cell_t *c = mut(x, y);
    c->type = PT_SPRK; c->life = 6; c->ctype = PT_WIRE; c->vx = c->vy = 0;
}
static int gate_output_sparks(int frames, int inW, int inE, int ox, int oy)
{
    int i, hit = 0;
    for (i = 0; i < frames; i++) {
        if (i % 3 == 0) {
            if (inW) spark_in(99, 100);
            if (inE) spark_in(101, 100);
        }
        sim_step();
        if (at(ox, oy) == PT_SPRK) hit++;
    }
    return hit;
}

int main(void)
{
    /* --- GENR без вращения молчит --- */
    sim_init();
    put(100, 100, PT_GENR); put(101, 100, PT_WIRE); put(100, 101, PT_WIRE);
    steps(200);
    printf("  genr idle sprk=%d\n", count_in(PT_SPRK, 95, 95, 110, 110));
    CHECK("genr_idle_no_spark", count_in(PT_SPRK, 95, 95, 110, 110) == 0);

    /* --- GENR у ступицы большой машины пресета искрит от вращения --- */
    sim_init();
    sim_preset(SIM_PRESET_STEAM);
    { int i, hits = 0, genr = at(561, 196);
      printf("  preset genr at hub=%d wire=%d\n", genr, at(562, 196));
      CHECK("preset_has_genr", genr == PT_GENR);
      for (i = 0; i < 900; i++) {
          sim_step();
          if (count_in(PT_SPRK, 555, 185, 600, 210) > 0) hits++;
      }
      printf("  genr spinning spark-frames=%d\n", hits);
      CHECK("genr_sparks_when_spinning", hits >= 20); }

    /* --- Вентили: проверяем таймеры входов в ctype (hi=tW, lo=tE).
     * Искра по диагонали прыгает с входа на выходной провод и без
     * вентиля, поэтому сам факт искры на (100,99) логику не доказывает. --- */
    sim_init();
    put(100, 100, PT_ANDG); put(100, 99, PT_WIRE);
    { int tW, tE, i;
      for (i = 0; i < 120; i++) { if (i % 3 == 0) spark_in(99, 100); sim_step(); }
      tW = (mut(100, 100)->ctype >> 8) & 0xFF; tE = mut(100, 100)->ctype & 0xFF;
      printf("  and(1,0) timers tW=%d tE=%d\n", tW, tE);
      CHECK("and_gate_one_input_timer", tW > 0 && tE == 0); }
    /* AND без входов молчит полностью */
    sim_init();
    put(100, 100, PT_ANDG); put(100, 99, PT_WIRE);
    { int h = gate_output_sparks(240, 0, 0, 100, 99);
      printf("  and(0,0) out-spark frames=%d\n", h);
      CHECK("and_gate_idle_silent", h == 0); }
    /* AND оба входа: таймеры подняты и выход искрит */
    sim_init();
    put(100, 100, PT_ANDG); put(100, 99, PT_WIRE);
    { int tW, tE, h, i;
      for (i = 0; i < 120; i++) { if (i % 3 == 0) { spark_in(99, 100); spark_in(101, 100); } sim_step(); }
      tW = (mut(100, 100)->ctype >> 8) & 0xFF; tE = mut(100, 100)->ctype & 0xFF;
      h = gate_output_sparks(120, 1, 1, 100, 99);
      printf("  and(1,1) timers tW=%d tE=%d out=%d\n", tW, tE, h);
      CHECK("and_gate_both_timers", tW > 0 && tE > 0);
      CHECK("and_gate_both_inputs", h >= 3); }

    /* --- OR: один вход поднимает свой таймер --- */
    sim_init();
    put(100, 100, PT_ORG); put(100, 99, PT_WIRE);
    { int tW, tE, i;
      for (i = 0; i < 120; i++) { if (i % 3 == 0) spark_in(101, 100); sim_step(); }
      tW = (mut(100, 100)->ctype >> 8) & 0xFF; tE = mut(100, 100)->ctype & 0xFF;
      printf("  or(0,1) timers tW=%d tE=%d\n", tW, tE);
      CHECK("or_gate_east_timer", tW == 0 && tE > 0); }
    sim_init();
    put(100, 100, PT_ORG); put(100, 99, PT_WIRE);
    { int h = gate_output_sparks(240, 0, 0, 100, 99);
      CHECK("or_gate_idle_silent", h == 0); }

    /* --- XOR: таймеры обоих входов подняты (выход при этом выкл.) --- */
    sim_init();
    put(100, 100, PT_XORG); put(100, 99, PT_WIRE);
    { int tW, tE, i;
      for (i = 0; i < 120; i++) { if (i % 3 == 0) { spark_in(99, 100); spark_in(101, 100); } sim_step(); }
      tW = (mut(100, 100)->ctype >> 8) & 0xFF; tE = mut(100, 100)->ctype & 0xFF;
      printf("  xor(1,1) timers tW=%d tE=%d\n", tW, tE);
      CHECK("xor_gate_both_timers", tW > 0 && tE > 0); }
    sim_init();
    put(100, 100, PT_XORG); put(100, 99, PT_WIRE);
    { int h = gate_output_sparks(240, 0, 0, 100, 99);
      CHECK("xor_gate_idle_silent", h == 0); }

    /* --- NOT: без входа искрит вправо, с входом - нет --- */
    sim_init();
    put(100, 100, PT_NOTG); put(101, 100, PT_WIRE);
    { int h = gate_output_sparks(240, 0, 0, 101, 100);
      printf("  not(0) out-spark frames=%d\n", h);
      CHECK("not_gate_idle_sparks", h >= 3); }
    sim_init();
    put(100, 100, PT_NOTG); put(101, 100, PT_WIRE);
    { int h2 = 0, i;
      for (i = 0; i < 200; i++) {
          if (i % 3 == 0) spark_in(99, 100);
          sim_step();
          if (at(101, 100) == PT_SPRK) h2++;
      }
      printf("  not(1) out-spark frames=%d\n", h2);
      CHECK("not_gate_with_input_silent", h2 == 0); }

    /* --- Кисть-квадрат и кисть-линия --- */
    sim_init();
    sim_paint_square(100, 100, 2, PT_SAND);
    { int n = count_in(PT_SAND, 90, 90, 110, 110);
      printf("  square r2 sand=%d\n", n);
      CHECK("brush_square", n == 25); }
    sim_init();
    sim_paint_line(50, 50, 72, 50, 0, PT_SAND);
    { int n = count_in(PT_SAND, 40, 48, 80, 52);
      printf("  line sand=%d\n", n);
      CHECK("brush_line", n >= 23); }
    sim_init();
    sim_paint_line(50, 50, 50, 50, 1, PT_SAND);
    { int n = count_in(PT_SAND, 40, 40, 60, 60);
      printf("  line point r1 sand=%d\n", n);
      CHECK("brush_line_point", n == 5); }
    /* диагональ 45°: ровно 31 клетка, ничего за пределами сегмента
     * (старый Брезенхем уезжал за конец и штамповал до guard=8192) */
    sim_init();
    sim_paint_line(50, 50, 80, 80, 0, PT_SAND);
    { int n = count_type(PT_SAND);
      printf("  line diag sand=%d\n", n);
      CHECK("brush_line_diag", n == 31); }
    /* крутая линия: 41 шаг по Y */
    sim_init();
    sim_paint_line(50, 50, 55, 90, 0, PT_SAND);
    { int n = count_type(PT_SAND);
      printf("  line steep sand=%d\n", n);
      CHECK("brush_line_steep", n == 41); }
    /* обратное направление (вверх-влево) */
    sim_init();
    sim_paint_line(80, 90, 50, 50, 0, PT_SAND);
    { int n = count_type(PT_SAND);
      printf("  line rev sand=%d\n", n);
      CHECK("brush_line_rev", n == 41); }
    /* толстая диагональ r=2: клетки только около сегмента, концовка круглая */
    sim_init();
    sim_paint_line(50, 50, 80, 80, 2, PT_SAND);
    { int n = count_type(PT_SAND);
      int stray = count_in(PT_SAND, 0, 0, 47, 200) + count_in(PT_SAND, 84, 0, 959, 200);
      printf("  line thick sand=%d stray=%d\n", n, stray);
      CHECK("brush_line_thick", n > 100 && stray == 0); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
