/* Хост-тесты v30: эталонные реакции ACID/BASE/CAUS/NEUT/PLNT/PROT/ICEI/SNOW/SLTW.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -I/home/user/tests/vitastub -o /tmp/simtest23 simtest23.c sim.c materials.c -lm */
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
static void spawn_neutron(int x, int y, int vx, int vy) { put(x, y, PT_NEUT); mut(x, y)->vx = (int8_t)vx; mut(x, y)->vy = (int8_t)vy; mut(x, y)->life = 3000; }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i, ok;

    /* --- ACID + GUNP -> 2xFIRE --- */
    sim_init(); box(440, 200, 520, 260);
    fill(450, 250, 510, 255, PT_GUNP); fill(450, 244, 510, 249, PT_ACID);
    ok = 0; for (i = 0; i < 300 && !ok; i++) { sim_step(); if (count_in(PT_FIRE, 445, 240, 515, 258) > 0) ok = 1; }
    CHECK("acid_gunp_fire", ok);

    /* --- ACID + LITH -> H2 --- */
    sim_init(); box(440, 200, 520, 260);
    fill(450, 250, 510, 255, PT_LITH); fill(450, 244, 510, 249, PT_ACID);
    ok = 0; for (i = 0; i < 2500 && !ok; i++) { sim_step(); if (count_type(PT_H2) > 0) ok = 1; }
    CHECK("acid_lith_h2", ok);

    /* --- ACID + WTRV -> CAUS --- */
    sim_init(); box(440, 230, 520, 270);
    fill(450, 260, 510, 265, PT_WTRV); fill(450, 254, 510, 259, PT_ACID);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_CAUS) > 0) ok = 1; }
    CHECK("acid_wtrv_caus", ok);

    /* --- GLAS защищает древесину от ACID (3x3) --- */
    sim_init(); box(440, 210, 520, 250);
    fill(450, 235, 510, 245, PT_WOOD); fill(450, 232, 510, 234, PT_GLAS); fill(450, 226, 510, 231, PT_ACID);
    { int w0 = count_type(PT_WOOD); steps(150);
      CHECK("acid_glas_shield", count_type(PT_WOOD) >= w0 * 9 / 10); }

    /* --- BASE кипит в BOYL (темп форсится тестом) --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 240, 490, 245, PT_BASE);
    ok = 0; for (i = 0; i < 1500 && !ok; i++) { set_temp_rect(450, 240, 490, 245, 3000); sim_step(); if (count_type(PT_BOYL) > 0) ok = 1; }
    CHECK("base_boyl", ok);

    /* --- BASE замерзает в ICEI(BASE) --- */
    sim_init(); box(440, 210, 520, 260);
    fill(460, 240, 480, 245, PT_BASE);
    for (i = 0; i < 80; i++) { set_temp_rect(460, 240, 480, 245, -500); sim_step(); }
    ok = 0; { int x, y; for (y = 238; y <= 247 && !ok; y++) for (x = 458; x <= 482 && !ok; x++) if (at(x, y) == PT_ICEI && mut(x, y)->ctype == PT_BASE) ok = 1; }
    CHECK("base_freeze_icei_base", ok);

    /* --- BASE нейтрализует ACID -> SLTW --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 250, 480, 255, PT_BASE); fill(481, 250, 510, 255, PT_ACID);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_SLTW) > 0) ok = 1; }
    CHECK("base_acid_sltw", ok);

    /* --- BASE + OIL -> SOAP --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 250, 480, 255, PT_BASE); fill(481, 250, 510, 255, PT_OIL);
    steps(60);
    CHECK("base_oil_soap", count_type(PT_SOAP) > 0);

    /* --- BASE + BCOL -> GUNP --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 250, 500, 255, PT_BCOL); fill(450, 244, 500, 249, PT_BASE);
    ok = 0; for (i = 0; i < 600 && !ok; i++) { sim_step(); if (count_type(PT_GUNP) > 0) ok = 1; }
    CHECK("base_bcol_gunp", ok);

    /* --- CAUS растворяет WOOD --- */
    sim_init(); box(440, 220, 520, 245);
    fill(450, 238, 510, 242, PT_WOOD); fill(450, 231, 510, 237, PT_CAUS);
    { int w0 = count_type(PT_WOOD); steps(2000);
      printf("  caus wood %d->%d\n", w0, count_type(PT_WOOD));
      CHECK("caus_dissolves_wood", count_type(PT_WOOD) < w0 - 5); }

    /* --- CAUS + GAS при давлении -> RFRG --- */
    sim_init(); box(440, 220, 520, 255);
    fill(450, 232, 510, 240, PT_GAS); fill(450, 241, 510, 248, PT_CAUS);
    ok = 0; for (i = 0; i < 600 && !ok; i++) { sim_debug_set_pv(480, 240, 100); sim_step(); if (count_type(PT_RFRG) > 0) ok = 1; }
    CHECK("caus_gas_rfrg", ok);

    /* --- SLTW растёт от SALT --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 248, 510, 255, PT_SALT); fill(450, 240, 510, 247, PT_SLTW);
    { int s0 = count_type(PT_SLTW); steps(3000);
      printf("  sltw %d->%d\n", s0, count_type(PT_SLTW));
      CHECK("sltw_from_salt", count_type(PT_SLTW) > s0 + 3); }

    /* --- SLTW убивает PLNT --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 510, 255, PT_SLTW); put(480, 249, PT_PLNT);
    ok = 0; for (i = 0; i < 2000 && !ok; i++) { sim_step(); if (at(480, 249) == PT_NONE) ok = 1; }
    CHECK("sltw_kills_plnt", ok);

    /* --- SLTW гасит FIRE --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 510, 255, PT_SLTW); put(480, 249, PT_FIRE);
    ok = 0; for (i = 0; i < 120 && !ok; i++) { sim_step(); if (count_type(PT_FIRE) == 0) ok = 1; }
    CHECK("sltw_quenches_fire", ok);

    /* --- ICEI + SALT -> SLTW (тёплый лёд) --- */
    sim_init(); box(440, 210, 520, 265);
    fill(460, 246, 480, 248, PT_SALT); fill(460, 240, 480, 245, PT_ICEI);
    ok = 0; for (i = 0; i < 1500 && !ok; i++) { set_temp_rect(460, 240, 480, 245, -100); sim_step(); if (count_type(PT_SLTW) > 0) ok = 1; }
    CHECK("icei_salt_sltw", ok);

    /* --- ICEI(FRZW) самоохлаждается против обычного ICEI --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 230, 457, 232, PT_ICEI); fill(470, 230, 477, 232, PT_ICEI);
    { int x, y; for (y = 230; y <= 232; y++) for (x = 450; x <= 457; x++) mut(x, y)->ctype = PT_FRZW; }
    set_temp_rect(450, 230, 457, 232, -500); set_temp_rect(470, 230, 477, 232, -500);
    steps(60);
    { int x, y, sa = 0, sb = 0;
      for (y = 230; y <= 232; y++) { for (x = 450; x <= 457; x++) sa += sim_debug_temp(x, y); for (x = 470; x <= 477; x++) sb += sim_debug_temp(x, y); }
      printf("  frzw avg=%d plain avg=%d\n", sa / 24, sb / 24);
      CHECK("icei_frzw_cools", sa / 24 < sb / 24 - 150); }

    /* --- FRZZ превращает ICEI в FRZW --- */
    sim_init(); box(440, 225, 520, 265);
    fill(460, 240, 480, 264, PT_ICEI);
    { int y; for (y = 240; y <= 264; y++) put(482, y, PT_WL_WALL); } /* канал для жидкого FRZZ */
    fill(481, 260, 481, 264, PT_FRZZ);
    ok = 0; for (i = 0; i < 400 && !ok; i++) { sim_step(); int x, y; for (y = 238; y <= 266 && !ok; y++) for (x = 458; x <= 482 && !ok; x++) if (at(x, y) == PT_ICEI && mut(x, y)->ctype == PT_FRZW) ok = 1; }
    CHECK("icei_frzz_spreads", ok);

    /* --- NEUT: WATR -> DSTW на пролёте --- */
    sim_init(); box(440, 210, 520, 260);
    fill(450, 220, 510, 255, PT_WATR); spawn_neutron(444, 230, 1, 0);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_DSTW) > 0) ok = 1; }
    CHECK("neut_watr_dstw", ok);

    /* --- NEUT: DUST -> FWRK сканом --- */
    sim_init(); box(440, 220, 520, 242);
    fill(450, 233, 510, 239, PT_DUST); spawn_neutron(480, 225, 0, 1);
    ok = 0; for (i = 0; i < 1200 && !ok; i++) { sim_step(); if (count_type(PT_FWRK) > 0) ok = 1; }
    CHECK("neut_dust_fwrk", ok);

    /* --- NEUT: EXOT даёт жизнь 1500 --- */
    sim_init(); box(440, 220, 520, 242);
    fill(450, 233, 510, 239, PT_EXOT); spawn_neutron(480, 225, 0, 1);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); int x, y; for (y = 221; y <= 232 && !ok; y++) for (x = 441; x <= 519 && !ok; x++) if (at(x, y) == PT_NEUT && mut(x, y)->life >= 1500) ok = 1; }
    CHECK("neut_exot_life", ok);

    /* --- NEUT: TTAN поглощает нейтрон --- */
    sim_init(); box(440, 220, 520, 242);
    fill(450, 233, 510, 239, PT_TTAN); spawn_neutron(480, 225, 0, 1);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_NEUT) == 0) ok = 1; }
    CHECK("neut_ttan_kills", ok);

    /* --- NEUT: мутация SEED --- */
    sim_init(); box(440, 220, 520, 242);
    fill(450, 233, 510, 239, PT_SEED); spawn_neutron(480, 225, 0, 1);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); int x, y; for (y = 231; y <= 241 && !ok; y++) for (x = 448; x <= 512 && !ok; x++) if (at(x, y) == PT_SEED && mut(x, y)->ctype != 0) ok = 1; }
    CHECK("neut_seed_mutates", ok);

    /* --- NEUT: горячий BASE -> LRBD --- */
    sim_init(); box(440, 210, 520, 245);
    fill(450, 228, 510, 239, PT_BASE); spawn_neutron(480, 215, 0, 1);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { set_temp_rect(450, 228, 510, 239, 1000); sim_step(); if (count_type(PT_LRBD) > 0) ok = 1; }
    CHECK("neut_base_lrbd", ok);

    /* --- PLNT распространяется по WATR --- */
    sim_init(); box(440, 200, 520, 280);
    fill(450, 270, 510, 272, PT_WOOD); fill(461, 262, 500, 269, PT_WATR); put(460, 269, PT_PLNT);
    { int p0 = count_type(PT_PLNT); steps(3000);
      printf("  plnt %d->%d\n", p0, count_type(PT_PLNT));
      CHECK("plnt_spreads_water", count_type(PT_PLNT) > p0 + 3); }

    /* --- PLNT у WOOD растит VINE --- */
    sim_init(); box(440, 200, 520, 280);
    fill(450, 250, 470, 260, PT_WOOD); put(471, 255, PT_PLNT);
    ok = 0; for (i = 0; i < 3000 && !ok; i++) { sim_step(); if (count_type(PT_VINE) > 0) ok = 1; }
    CHECK("plnt_vine_wood", ok);

    /* --- PROT + LCRY -> PHOT --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 240, 470, 250, PT_LCRY); put(471, 245, PT_PROT);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { int x, y; for (y = 240; y <= 250; y++) for (x = 450; x <= 470; x++) if (at(x, y) == PT_LCRY) mut(x, y)->life = 100; sim_step(); if (count_type(PT_PHOT) > 0) ok = 1; }
    CHECK("prot_lcry_phot", ok);

    /* --- горячий PROT поджигает WOOD --- */
    sim_init(); box(440, 210, 520, 265);
    fill(450, 240, 470, 250, PT_WOOD); put(471, 245, PT_PROT);
    ok = 0; for (i = 0; i < 300 && !ok; i++) { sim_debug_set_temp(471, 245, 20000); sim_step(); if (count_in(PT_FIRE, 448, 238, 473, 252) > 0) ok = 1; }
    CHECK("prot_hot_ignites", ok);

    /* --- PROT уничтожает RSSS --- */
    sim_init(); box(440, 220, 520, 265);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (at(480, 240) != PT_PROT) put(480, 240, PT_PROT);
        if (at(481, 240) != PT_RSSS) put(481, 240, PT_RSSS);
        sim_step();
        if (at(480, 240) == PT_NONE) ok = 1;
    }
    CHECK("prot_rsss_kill", ok);

    /* --- PROT снимает искру (становится проводником) --- */
    sim_init(); box(440, 220, 520, 265);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (at(480, 240) != PT_PROT && at(480, 240) != PT_METL) put(480, 240, PT_PROT);
        put(481, 240, PT_SPRK); mut(481, 240)->ctype = PT_METL; mut(481, 240)->life = 4;
        sim_step();
        if (at(480, 240) == PT_METL) ok = 1;
    }
    CHECK("prot_absorbs_spark", ok);

    /* --- NEUT: PLNT -> WOOD --- */
    sim_init(); box(440, 220, 520, 242);
    fill(450, 233, 510, 239, PT_PLNT); spawn_neutron(480, 225, 0, 1);
    ok = 0; for (i = 0; i < 1200 && !ok; i++) { sim_step(); if (count_type(PT_WOOD) > 0) ok = 1; }
    CHECK("neut_plnt_wood", ok);

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
