/* Хост-тесты v29: лампочка накаливания PT_LAMP.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user/tests/vitastub -I/home/user -o /tmp/simtest22 tests/simtest22.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void spark_in(int x, int y)
{
    sim_cell_t *c = mut(x, y);
    c->type = PT_SPRK; c->life = 6; c->ctype = PT_WIRE; c->vx = c->vy = 0;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    /* --- Лампа без тока холодная --- */
    sim_init();
    put(100, 100, PT_LAMP); put(99, 100, PT_WIRE);
    steps(120);
    printf("  lamp idle temp=%d\n", sim_debug_temp(100, 100));
    CHECK("lamp_idle_cold", sim_debug_temp(100, 100) < 400);

    /* --- Искры рядом раскаляют лампу; прекратились - остывает --- */
    sim_init();
    put(100, 100, PT_LAMP); put(99, 100, PT_WIRE);
    { int i, t_hot = 0;
      for (i = 0; i < 160; i++) {
          if (i % 2 == 0) spark_in(99, 100);
          sim_step();
          if (sim_debug_temp(100, 100) > t_hot) t_hot = sim_debug_temp(100, 100);
      }
      printf("  lamp powered temp=%d type=%d\n", t_hot, at(100, 100));
      CHECK("lamp_heats_from_sparks", t_hot > 6000 && at(100, 100) == PT_LAMP);
      steps(600);
      printf("  lamp cooled temp=%d\n", sim_debug_temp(100, 100));
      CHECK("lamp_cools_down", sim_debug_temp(100, 100) < 500); }

    /* --- Искра проходит сквозь лампу на провод с другой стороны --- */
    sim_init();
    put(98, 100, PT_WIRE); put(99, 100, PT_LAMP); put(100, 100, PT_WIRE);
    { int i, hit = 0;
      for (i = 0; i < 200; i++) {
          if (i % 2 == 0) spark_in(98, 100);
          sim_step();
          if (at(100, 100) == PT_SPRK) hit++;
      }
      printf("  lamp pass-through east-spark frames=%d lampType=%d\n", hit, at(99, 100));
      CHECK("lamp_conducts_spark", hit >= 2 && at(99, 100) == PT_LAMP); }

    /* --- Пресет STEAM: лампа на проводке обмотки раскаляется --- */
    sim_init();
    sim_preset(SIM_PRESET_STEAM);
    { int i, t_max = 0;
      CHECK("preset_has_lamp", at(579, 196) == PT_LAMP);
      for (i = 0; i < 1200; i++) {
          sim_step();
          if (sim_debug_temp(579, 196) > t_max) t_max = sim_debug_temp(579, 196);
      }
      printf("  preset lamp temp=%d type=%d\n", t_max, at(579, 196));
      CHECK("preset_lamp_glows", t_max > 3000 && at(579, 196) == PT_LAMP); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
