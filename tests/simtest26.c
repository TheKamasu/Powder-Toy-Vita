/* Хост-тесты v30-f: PTNM/LITH/GEL/SPNG/THRM/PLSM/LAVA-химия.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -I/home/user/tests/vitastub -o /tmp/simtest26 simtest26.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void box(int x0, int y0, int x1, int y1) { int x, y; for (x = x0; x <= x1; x++) { put(x, y0, PT_WL_WALL); put(x, y1, PT_WL_WALL); } for (y = y0; y <= y1; y++) { put(x0, y, PT_WL_WALL); put(x1, y, PT_WL_WALL); } }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
static void set_temp_rect(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) sim_debug_set_temp(x, y, t); }
static void set_pv_rect(int x0, int y0, int x1, int y1, int p) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) sim_debug_set_pv(x, y, p); }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i, ok;

    /* --- PTNM: щит растёт от контакта --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_PTNM); put(481, 240, PT_SHLD1);
    sim_step();
    CHECK("ptnm_shld_grows", at(481, 240) == PT_SHLD2 && mut(481, 240)->life == 7);

    /* --- PTNM: ISZS -> PLUT --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_PTNM); put(481, 240, PT_ISZS);
    sim_step();
    CHECK("ptnm_iszs_plut", at(481, 240) == PT_PLUT);

    /* --- PTNM горячая: SMKE -> CO2 --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_PTNM); put(481, 240, PT_SMKE);
    ok = 0; for (i = 0; i < 60 && !ok; i++) { sim_debug_set_temp(480, 240, 15000); sim_step(); if (count_type(PT_CO2) > 0) ok = 1; }
    CHECK("ptnm_smke_co2", ok); /* дым уезжает вверх, конверсия в CO2 где-то рядом */

    /* --- PTNM горячая + pv: GAS -> INSL --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_PTNM); fill(481, 238, 490, 245, PT_GAS);
    ok = 0; for (i = 0; i < 120 && !ok; i++) {
        sim_debug_set_temp(480, 240, 15000);
        set_temp_rect(481, 238, 490, 245, 5000);
        set_pv_rect(481, 238, 490, 245, 100);
        sim_step();
        if (count_type(PT_INSL) > 0) ok = 1;
    }
    CHECK("ptnm_gas_insl", ok);

    /* --- PTNM горячая: RSST -> BIZR --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 259, PT_PTNM); put(481, 259, PT_RSST); /* на полу, зажата стенами: порошок не уползёт */
    put(482, 259, PT_WL_WALL); put(481, 258, PT_WL_WALL);
    ok = 0; for (i = 0; i < 60 && !ok; i++) { sim_debug_set_temp(480, 259, 15000); sim_step(); if (at(481, 259) == PT_BIZR) ok = 1; }
    CHECK("ptnm_rsst_bizr", ok);

    /* --- PTNM + H2 + O2 -> DSTW + SPRK(PTNM) --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_PTNM); put(481, 240, PT_H2); put(479, 240, PT_O2);
    ok = 0; for (i = 0; i < 30 && !ok; i++) { sim_step(); if (at(480, 240) == PT_SPRK && mut(480, 240)->ctype == PT_PTNM) ok = 1; }
    CHECK("ptnm_h2_o2", ok);

    /* --- PTNM быстрая проводимость: SPRK на оси +4 --- */
    sim_init(); box(455, 220, 505, 260);
    fill(480, 240, 480, 240, PT_PTNM); put(484, 240, PT_SPRK); mut(484, 240)->life = 2;
    sim_step();
    CHECK("ptnm_fast_cond", at(480, 240) == PT_SPRK && mut(480, 240)->ctype == PT_PTNM);

    /* --- LITH холодная: WATR -> H2 --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 250, 480, 255, PT_LITH); fill(460, 240, 480, 249, PT_WATR);
    steps(1); /* H2 образуется сразу; дальше LITH греется и H2 может сгореть */
    CHECK("lith_makes_h2", count_type(PT_H2) > 0);

    /* --- LITH горячая у воды: фитиль -> LAVA --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 250, PT_LITH); fill(470, 251, 490, 254, PT_WATR);
    ok = 0; for (i = 0; i < 200 && !ok; i++) { sim_debug_set_temp(480, 250, 3000); sim_step(); if (count_type(PT_LAVA) > 0) ok = 1; }
    CHECK("lith_hot_lava", ok);

    /* --- LITH поглощает CO2 (vy растёт) --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_LITH); fill(481, 238, 485, 242, PT_CO2);
    steps(3);
    CHECK("lith_absorbs_co2", mut(480, 240)->vy > 0); /* vy=carbonation растёт */

    /* --- GEL поглощает воду (ctype растёт, вода убывает) --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 250, 470, 252, PT_GEL); fill(471, 250, 480, 252, PT_WATR);
    { int w0 = count_type(PT_WATR);
      steps(120);
      printf("  gel wtr %d->%d\n", w0, count_type(PT_WATR));
      CHECK("gel_absorbs", count_type(PT_WATR) < w0); }

    /* --- GEL + CBNW -> CO2 --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 250, 470, 252, PT_GEL); fill(471, 250, 475, 252, PT_CBNW);
    ok = 0; for (i = 0; i < 600 && !ok; i++) { sim_step(); if (count_type(PT_CO2) > 0) ok = 1; }
    CHECK("gel_cbnw_co2", ok);

    /* --- SPNG поглощает воду --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 250, 470, 252, PT_SPNG); fill(471, 250, 480, 252, PT_WATR);
    { int w0 = count_type(PT_WATR);
      steps(30);
      printf("  spng wtr %d->%d life_check\n", w0, count_type(PT_WATR));
      CHECK("spng_absorbs", count_type(PT_WATR) < w0); }

    /* --- SPNG полная отжимает воду в пустоту --- */
    sim_init(); box(440, 200, 520, 265);
    fill(470, 250, 480, 255, PT_SPNG);
    { int x, y; for (y = 250; y <= 255; y++) for (x = 470; x <= 480; x++) mut(x, y)->life = 50; }
    steps(30);
    CHECK("spng_squeezes", count_type(PT_WATR) > 0);

    /* --- THRM плавится у FIRE в LAVA --- */
    sim_init(); box(440, 220, 520, 265);
    fill(470, 250, 480, 255, PT_THRM); put(475, 249, PT_FIRE);
    ok = 0; for (i = 0; i < 120 && !ok; i++) { sim_step(); if (count_type(PT_LAVA) > 0) ok = 1; }
    CHECK("thrm_melts_fire", ok);

    /* --- PLSM умирает по таймеру --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_PLSM);
    { int alive = count_type(PT_PLSM) == 1;
      steps(300);
      printf("  plsm alive_at_start=%d after=%d\n", alive, count_type(PT_PLSM));
      CHECK("plsm_dies", alive && count_type(PT_PLSM) == 0); }

    /* --- PLSM(NBLE) возвращается в NBLE --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_PLSM); mut(480, 240)->ctype = PT_NBLE; mut(480, 240)->life = 2;
    steps(10);
    CHECK("plsm_nble_back", count_type(PT_NBLE) > 0); /* PLSM уезжает газом, но превращается */

    /* --- LAVA(ROCK) при сильном разрежении -> STNE --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_LAVA); mut(480, 240)->ctype = PT_ROCK;
    { int k, found = 0, x, y;
      for (k = 0; k < 6 && !found; k++) { set_pv_rect(476, 236, 484, 244, -800); sim_step(); /* прямоугольник: воздушная диффузия не съедает pv в ноль */
        for (y = 238; y <= 258 && !found; y++) for (x = 470; x <= 490 && !found; x++)
          if (at(x, y) == PT_LAVA && mut(x, y)->ctype == PT_STNE) found = 1; }
      CHECK("lava_rock_rarefy", found); }

    /* --- LAVA + COAL -> LAVA(SLCN) --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 250, PT_LAVA); fill(470, 251, 490, 254, PT_COAL);
    ok = 0; for (i = 0; i < 400 && !ok; i++) { sim_debug_set_temp(480, 250, 15220); sim_step(); if (at(480, 250) == PT_LAVA && mut(480, 250)->ctype == PT_SLCN) ok = 1; }
    CHECK("lava_coal_slcn", ok);

    /* --- LAVA(SALT) укрепляет GLAS (life++) --- */
    sim_init(); box(440, 220, 520, 265);
    put(479, 251, PT_WL_WALL); put(480, 251, PT_WL_WALL); put(481, 251, PT_WL_WALL);
    put(480, 250, PT_LAVA); mut(480, 250)->ctype = PT_SALT;
    put(481, 250, PT_GLAS); put(482, 250, PT_GLAS);
    { int l0 = mut(481, 250)->life;
      steps(10);
      printf("  glas life %d->%d\n", l0, mut(481, 250)->life);
      CHECK("lava_salt_glass", mut(481, 250)->life > l0); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
