/* Хост-тесты v30-d: H2/O2/CO2/NBLE/ELEC/BOYL, IRON->BMTL, BMTL, GOLD, BRMT, CLST, THRM.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -I/home/user/tests/vitastub -o /tmp/simtest24 simtest24.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void box(int x0, int y0, int x1, int y1) { int x, y; for (x = x0; x <= x1; x++) { put(x, y0, PT_WL_WALL); put(x, y1, PT_WL_WALL); } for (y = y0; y <= y1; y++) { put(x0, y, PT_WL_WALL); put(x1, y, PT_WL_WALL); } }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
static void set_temp_rect(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) sim_debug_set_temp(x, y, t); }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i, ok;

    /* --- H2 у FIRE вспыхивает сам --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 240, 470, 250, PT_H2); put(471, 245, PT_FIRE);
    ok = 0; for (i = 0; i < 120 && !ok; i++) { sim_step(); if (count_in(PT_FIRE, 448, 238, 472, 252) > 1) ok = 1; }
    CHECK("h2_fire_ignites", ok);

    /* --- O2 у FIRE вспыхивает сам --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 240, 470, 250, PT_O2); put(471, 245, PT_FIRE);
    ok = 0; for (i = 0; i < 120 && !ok; i++) { sim_step(); if (count_in(PT_FIRE, 448, 238, 472, 252) > 1) ok = 1; }
    CHECK("o2_fire_ignites", ok);

    /* --- H2+O2+FIRE: цепочка tmp-битов даёт пар WTRV --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 240, 468, 250, PT_H2); fill(472, 240, 492, 250, PT_O2); put(470, 245, PT_FIRE);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_WTRV) > 0) ok = 1; }
    CHECK("h2_o2_steam_chain", ok);

    /* --- H2 + DESL при давлении -> OIL + WATR --- */
    sim_init(); box(440, 210, 520, 260);
    fill(460, 240, 470, 245, PT_DESL); fill(460, 246, 470, 250, PT_H2);
    ok = 0; for (i = 0; i < 600 && !ok; i++) { sim_debug_set_pv(465, 243, 200); sim_step(); if (at(465, 248) == PT_OIL || count_type(PT_OIL) > 0) ok = 1; }
    CHECK("h2_desl_oil", ok);

    /* --- CO2 гасит FIRE --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 480, 250, PT_CO2); put(481, 245, PT_FIRE); mut(481, 245)->life = 500;
    ok = 0; for (i = 0; i < 60 && !ok; i++) { sim_step(); if (at(481, 245) != PT_FIRE) ok = 1; }
    CHECK("co2_quenches_fire", ok);

    /* --- CO2 + WATR -> CBNW --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 500, 255, PT_WATR); fill(450, 244, 500, 249, PT_CO2);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_CBNW) > 0) ok = 1; }
    CHECK("co2_watr_cbnw", ok);

    /* --- BOYL + O2 -> WATR --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 250, 480, 255, PT_BOYL); fill(460, 244, 480, 249, PT_O2);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_WATR) > 0 && count_in(PT_WATR, 458, 248, 482, 257) > 0) ok = 1; }
    CHECK("boyl_o2_watr", ok);

    /* --- ELEC электролизует воду (O2/H2) --- */
    sim_init(); box(460, 220, 500, 260);
    fill(465, 235, 495, 255, PT_WATR);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (count_type(PT_O2) + count_type(PT_H2) > 0) { ok = 1; break; }
        if (count_type(PT_ELEC) == 0) put(480, 230, PT_ELEC);
        sim_step();
    }
    CHECK("elec_electrolysis", ok);

    /* --- ELEC на стекле рождает EMBR --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 255, PT_GLAS);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (count_type(PT_EMBR) > 0) { ok = 1; break; }
        if (count_type(PT_ELEC) == 0) put(480, 235, PT_ELEC);
        sim_step();
    }
    CHECK("elec_glas_embr", ok);

    /* --- ELEC на проводнике даёт SPRK --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 255, PT_METL);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (count_in(PT_SPRK, 468, 238, 492, 257) > 0) { ok = 1; break; }
        if (count_type(PT_ELEC) == 0) put(480, 235, PT_ELEC);
        sim_step();
    }
    CHECK("elec_conductor_sprk", ok);

    /* --- IRON + SALT -> BMTL --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 500, 255, PT_SALT); fill(450, 244, 500, 249, PT_IRON);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_BMTL) > 0) ok = 1; }
    CHECK("iron_salt_bmtl", ok);

    /* --- BMTL заражает METL --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 240, 460, 245, PT_BMTL); fill(461, 240, 480, 245, PT_METL);
    { int b0 = count_type(PT_BMTL); ok = 0;
      for (i = 0; i < 300 && !ok; i++) { int x, y; for (y = 240; y <= 245; y++) for (x = 450; x <= 460; x++) if (at(x, y) == PT_BMTL) mut(x, y)->life = 25; sim_step(); if (count_type(PT_BMTL) > b0) ok = 1; }
      printf("  bmtl spread %d->%d\n", b0, count_type(PT_BMTL));
      CHECK("bmtl_spreads", ok); }

    /* --- BMTL(tmp=1) -> BRMT --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 480, 245, PT_BMTL);
    { int x, y; for (y = 240; y <= 245; y++) for (x = 460; x <= 480; x++) mut(x, y)->life = 1; }
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_BRMT) > 0) ok = 1; }
    CHECK("bmtl_to_brmt", ok);

    /* --- GOLD очищает BMTL в IRON --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 480, 250, PT_BMTL); put(483, 245, PT_GOLD);
    { int x, y; for (y = 240; y <= 250; y++) for (x = 460; x <= 480; x++) mut(x, y)->life = 15; }
    ok = 0; for (i = 0; i < 1200 && !ok; i++) { sim_step(); if (count_type(PT_IRON) > 0) ok = 1; }
    CHECK("gold_purifies_bmtl", ok);

    /* --- GOLD ловит искру на расстоянии 4 --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_GOLD); put(484, 240, PT_SPRK); mut(484, 240)->life = 2;
    sim_step();
    CHECK("gold_catches_spark4", at(480, 240) == PT_SPRK && mut(480, 240)->ctype == PT_GOLD);

    /* --- горячий BRMT + BREC -> THRM --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 254, 465, 264, PT_BRMT); fill(466, 254, 480, 264, PT_BREC);
    ok = 0; for (i = 0; i < 3000 && !ok; i++) { set_temp_rect(450, 254, 465, 264, 6000); sim_step(); if (count_type(PT_THRM) > 0) ok = 1; }
    CHECK("brmt_brec_thrm", ok);

    /* --- CLST + NITR -> 2xBANG --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 475, 245, PT_CLST); fill(476, 240, 490, 245, PT_NITR);
    steps(10);
    CHECK("clst_nitr_bang", count_in(PT_BANG, 458, 238, 492, 247) > 20);

    /* --- CLST + WATR -> PSTS --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 500, 255, PT_WATR); fill(450, 244, 500, 249, PT_CLST);
    ok = 0; for (i = 0; i < 2000 && !ok; i++) { sim_step(); if (count_type(PT_PSTS) > 0) ok = 1; }
    CHECK("clst_watr_psts", ok);

    /* --- THRM у LAVA -> LAVA(BMTL) --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 240, 465, 250, PT_THRM); fill(466, 240, 485, 250, PT_LAVA);
    { int t0 = count_type(PT_THRM);
      ok = 0; for (i = 0; i < 1500 && !ok; i++) { sim_step(); if (count_type(PT_THRM) < t0) ok = 1; } }
    CHECK("thrm_melts_to_lava_bmtl", ok);
    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
