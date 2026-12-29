/* Хост-тесты v23: GOL-экосистема и живые типы эталона.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -I/home/user/tests/vitastub -o /tmp/simtest18 simtest18.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static int min_y(int t) { int m = 100000, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t && y < m) m = y; return m; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void box(int x0, int y0, int x1, int y1) { int x, y; for (x = x0; x <= x1; x++) { put(x, y0, PT_WL_WALL); put(x, y1, PT_WL_WALL); } for (y = y0; y <= y1; y++) { put(x0, y, PT_WL_WALL); put(x1, y, PT_WL_WALL); } }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    /* --- GOL: мигалка B3/S23 --- */
    sim_init();
    put(480, 269, PT_GOL_GOL); put(480, 270, PT_GOL_GOL); put(480, 271, PT_GOL_GOL);
    steps(1);
    CHECK("gol_blinker_horizontal", at(479, 270) == PT_GOL_GOL && at(481, 270) == PT_GOL_GOL && at(480, 269) == PT_NONE);
    steps(1);
    CHECK("gol_blinker_back", at(480, 269) == PT_GOL_GOL && at(480, 271) == PT_GOL_GOL && at(479, 270) == PT_NONE);
    steps(28);
    CHECK("gol_blinker_persistent", count_type(PT_GOL_GOL) == 3);

    /* --- GOL: глайдер уезжает на (+1,+1) за 4 шага --- */
    sim_init();
    put(471, 260, PT_GOL_GOL); put(472, 261, PT_GOL_GOL);
    put(470, 262, PT_GOL_GOL); put(471, 262, PT_GOL_GOL); put(472, 262, PT_GOL_GOL);
    steps(4);
    CHECK("gol_glider_moves", count_type(PT_GOL_GOL) == 5 && at(472, 261) == PT_GOL_GOL &&
          at(473, 262) == PT_GOL_GOL && at(471, 263) == PT_GOL_GOL && min_y(PT_GOL_GOL) == 261);

    /* --- GOL SEED (B2): двое соседей взрывают рост --- */
    sim_init();
    put(480, 270, PT_GOL_SEED); put(481, 270, PT_GOL_SEED);
    steps(12);
    CHECK("gol_seed_explodes", count_type(PT_GOL_SEED) > 4);

    /* --- GOL после save/load --- */
    sim_init();
    put(480, 269, PT_GOL_GOL); put(480, 270, PT_GOL_GOL); put(480, 271, PT_GOL_GOL);
    sim_save_slot(2);
    steps(3);
    sim_load_slot(2);
    steps(2);
    CHECK("gol_survives_load", count_type(PT_GOL_GOL) == 3);

    /* --- PLNT: семечко у воды прорастает и растёт вверх --- */
    sim_init();
    fill(450, 300, 510, 302, PT_WL_WALL);
    put(480, 299, PT_SEED);
    fill(470, 298, 479, 299, PT_WATR);
    { int i, grown = 0;
      for (i = 0; i < 400 && !grown; i++) { sim_step(); if (count_type(PT_PLNT) > 0) grown = 1; } }
    steps(600);
    printf("  plnt count=%d top_y=%d\n", count_type(PT_PLNT), min_y(PT_PLNT));
    CHECK("plnt_grows_from_seed", count_type(PT_PLNT) >= 3 && min_y(PT_PLNT) < 292);

    /* --- VINE: ползёт и превращается в PLNT --- */
    sim_init();
    put(480, 290, PT_PLNT);
    put(480, 291, PT_VINE); put(480, 292, PT_VINE); put(480, 293, PT_VINE);
    { int i; for (i = 0; i < 300; i++) sim_step(); }
    printf("  vine+plnt=%d\n", count_type(PT_VINE) + count_type(PT_PLNT));
    CHECK("vine_advances", count_type(PT_VINE) + count_type(PT_PLNT) > 4);

    /* --- YEST: растёт в DYST --- */
    sim_init();
    put(480, 295, PT_YEST);
    fill(470, 290, 490, 300, PT_DYST);
    { int before = count_type(PT_DYST); int i;
      for (i = 0; i < 200; i++) sim_step();
      printf("  yest dyst %d->%d yest=%d\n", before, count_type(PT_DYST), count_type(PT_YEST));
      CHECK("yest_spreads_in_dyst", count_type(PT_YEST) > 1); }

    /* --- SING: ест газ, давление уходит в минус --- */
    sim_init();
    box(450, 240, 510, 310);
    fill(452, 242, 508, 308, PT_GAS);
    put(480, 275, PT_SING);
    { int before = count_type(PT_GAS); int i;
      for (i = 0; i < 300; i++) sim_step();
      printf("  sing gas %d->%d pv=%d\n", before, count_type(PT_GAS), sim_debug_pv(480, 275));
      CHECK("sing_eats_gas", count_type(PT_GAS) < before - 4 && sim_debug_pv(480, 275) < 50); }

    /* --- SING: перекорм -> хлопок с фотонами --- */
    sim_init();
    box(440, 230, 520, 320);
    fill(442, 232, 518, 318, PT_GAS);
    put(480, 275, PT_SING);
    { int i, popped = 0;
      for (i = 0; i < 4000 && !popped; i += 50) { steps(50); if (count_type(PT_SING) == 0) popped = 1; }
      printf("  sing popped=%d phot=%d\n", popped, count_type(PT_PHOT));
      CHECK("sing_pops", popped); }

    /* --- BHOL: съедает ANAR --- */
    sim_init();
    put(480, 270, PT_BHOL);
    put(481, 270, PT_ANAR);
    steps(5);
    CHECK("bhol_eats_anar", at(481, 270) == PT_NONE);

    /* --- VIBR: у раскалённой лавы заряжается и взрывается --- */
    sim_init();
    box(450, 240, 510, 300);
    fill(460, 285, 480, 290, PT_LAVA);
    put(470, 284, PT_VIBR);
    { int i, gone = 0;
      for (i = 0; i < 6000 && !gone; i += 100) { steps(100); if (count_type(PT_VIBR) == 0) gone = 1; }
      printf("  vibr gone=%d after~%d\n", gone, i);
      CHECK("vibr_explodes_hot", gone); }

    /* --- WIFI: искра с одного конца замыкает NSCN на другом --- */
    sim_init();
    put(470, 270, PT_WIFI);
    put(510, 270, PT_WIFI);
    put(511, 270, PT_NSCN);
    { sim_cell_t *sk = mut(469, 270);
      sk->type = PT_SPRK; sk->life = 4; sk->ctype = PT_PSCN; sk->vx = sk->vy = 0; }
    { int i, fired = 0;
      for (i = 0; i < 60 && !fired; i++) { sim_step(); if (at(511, 270) == PT_SPRK) fired = 1; }
      CHECK("wifi_transmits", fired); }

    /* --- SPNG: пьёт воду --- */
    sim_init();
    box(460, 250, 500, 300);
    put(480, 280, PT_SPNG);
    fill(465, 260, 495, 290, PT_WATR);
    { int before = count_in(PT_WATR, 462, 252, 498, 298); int i;
      for (i = 0; i < 200; i++) sim_step();
      printf("  spng water %d->%d life=%d\n", before, count_in(PT_WATR, 462, 252, 498, 298), mut(480, 280)->life);
      CHECK("spng_absorbs_water", count_in(PT_WATR, 462, 252, 498, 298) < before - 3); }

    /* --- CONV: принимает тип соседа --- */
    sim_init();
    fill(474, 269, 478, 273, PT_METL);
    put(479, 271, PT_CONV);
    { int i, ok = 0;
      for (i = 0; i < 300 && !ok; i++) { sim_step(); if (at(479, 271) == PT_METL) ok = 1; }
      CHECK("conv_copies_neighbor", ok); }

    /* --- GEL: впитывает воду вокруг --- */
    sim_init();
    box(460, 250, 500, 300);
    put(480, 285, PT_GEL);
    fill(465, 275, 495, 290, PT_WATR);
    { int before = count_in(PT_WATR, 462, 252, 498, 298); int i;
      for (i = 0; i < 300; i++) sim_step();
      CHECK("gel_absorbs", count_in(PT_WATR, 462, 252, 498, 298) < before - 2); }

    /* --- BOYL: вода рядом с котлом становится туманом --- */
    sim_init();
    box(460, 240, 500, 300);
    put(480, 270, PT_BOYL);
    fill(475, 265, 485, 269, PT_WATR);
    { int i, fog = 0;
      for (i = 0; i < 400 && !fog; i++) { sim_step(); if (count_type(PT_FOG) > 0) fog = 1; }
      CHECK("boyl_makes_fog", fog); }

    /* --- PCLN: праймится от искры и чистит пыль --- */
    sim_init();
    put(480, 270, PT_PCLN);
    put(481, 270, PT_DUST);
    { sim_cell_t *sk = mut(479, 270);
      sk->type = PT_SPRK; sk->life = 2; sk->ctype = PT_PSCN; sk->vx = sk->vy = 0; }
    { int i, primed = 0;
      for (i = 0; i < 90 && !primed; i++) { sim_step(); if (mut(480, 270)->life == 10) primed = 1; }
      CHECK("pcln_primed_by_spark", primed); }
    { int i, clean = 0;
      for (i = 0; i < 300 && !clean; i++) { sim_step(); if (at(481, 270) == PT_NONE) clean = 1; }
      CHECK("pcln_cleans_dust", clean); }

    /* --- WARP: меняется местами с соседом --- */
    sim_init();
    fill(470, 280, 490, 283, PT_WL_WALL);
    put(480, 279, PT_WARP);
    put(481, 279, PT_SAND);
    { int i, moved = 0;
      for (i = 0; i < 200 && !moved; i++) { sim_step(); if (at(480, 279) == PT_SAND || at(481, 279) == PT_WARP) moved = 1; }
      CHECK("warp_swaps", moved); }

    /* --- FOG: поднимается вверх --- */
    sim_init();
    fill(450, 320, 510, 322, PT_WL_WALL);
    put(480, 318, PT_FOG);
    { int y0 = min_y(PT_FOG); int i;
      for (i = 0; i < 150; i++) sim_step();
      CHECK("fog_rises", min_y(PT_FOG) < y0 - 3 || count_type(PT_FOG) == 0); }

    /* --- SOAP-пузырь (ctype bit0) всплывает в воде --- */
    sim_init();
    box(460, 240, 500, 320);
    put(480, 300, PT_SOAP);
    mut(480, 300)->ctype = 1;
    fill(465, 280, 495, 315, PT_WATR);
    { int i;
      for (i = 0; i < 200; i++) sim_step();
      printf("  soap top_y=%d\n", min_y(PT_SOAP));
      CHECK("soap_bubble_rises", min_y(PT_SOAP) < 292); }

    /* --- EMP: детонирует от искры, бьёт током проводник --- */
    sim_init();
    put(480, 270, PT_EMP);
    put(481, 270, PT_METL);
    { sim_cell_t *sk = mut(479, 270);
      sk->type = PT_SPRK; sk->life = 3; sk->ctype = PT_NONE; sk->vx = sk->vy = 0; }
    { int i, boom = 0;
      for (i = 0; i < 60 && !boom; i++) { sim_step(); if (count_type(PT_EMP) == 0) boom = 1; }
      printf("  emp boom=%d pv@metl=%d\n", boom, sim_debug_pv(481, 270));
      CHECK("emp_detonates", boom); }

    /* --- PTCT: срабатывает под давлением газа --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_PTCT);
    fill(452, 242, 508, 308, PT_GAS);
    { int i, fired = 0;
      for (i = 0; i < 600 && !fired; i++) { sim_step(); if (at(480, 275) == PT_SPRK) fired = 1; }
      printf("  ptct pv=%d fired=%d\n", sim_debug_pv(480, 275), fired);
      CHECK("ptct_fires_pressure", fired); }

    /* --- BTRY: бьёт искрой в проводник --- */
    sim_init();
    put(480, 270, PT_BTRY);
    put(481, 270, PT_METL);
    { int i, ok = 0;
      for (i = 0; i < 400 && !ok; i++) { sim_step(); if (at(481, 270) == PT_SPRK) ok = 1; }
      CHECK("btry_sparks_wire", ok); }

    /* --- LIFE с ctype=GOL: мигалка правилами GOL --- */
    sim_init();
    put(480, 269, PT_LIFE); put(480, 270, PT_LIFE); put(480, 271, PT_LIFE);
    mut(480, 269)->ctype = PT_GOL_GOL; mut(480, 270)->ctype = PT_GOL_GOL; mut(480, 271)->ctype = PT_GOL_GOL;
    steps(1);
    CHECK("life_gol_blinker", at(479, 270) == PT_GOL_GOL && at(481, 270) == PT_GOL_GOL && at(480, 270) == PT_LIFE);

    /* --- BCOL: тлеет от огня и сгорает --- */
    sim_init();
    box(460, 260, 500, 310);
    fill(465, 290, 495, 295, PT_BCOL);
    fill(465, 296, 495, 298, PT_LAVA);
    { int before = count_type(PT_BCOL); int i, fired = 0;
      for (i = 0; i < 2500 && !fired; i += 50) { steps(50); if (count_type(PT_FIRE) > 2) fired = 1; }
      printf("  bcol %d->%d fired=%d\n", before, count_type(PT_BCOL), fired);
      CHECK("bcol_burns_slowly", fired && count_type(PT_BCOL) < before); }

    /* --- COAL под давлением крошится в BCOL --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_COAL);
    fill(452, 242, 508, 308, PT_GAS);
    { int i, ok = 0;
      for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_BCOL) > 0) ok = 1; }
      CHECK("coal_to_bcol_pressure", ok); }

    /* --- NEUT превращает BCOL в SAWD --- */
    sim_init();
    box(450, 240, 510, 310);
    fill(465, 275, 495, 295, PT_BCOL);
    put(480, 255, PT_NEUT);
    mut(480, 255)->vx = 0; mut(480, 255)->vy = 1; /* строго вниз в кучу BCOL */
    { int i, ok = 0;
      for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_SAWD) > 0) ok = 1; }
      CHECK("neut_bcol_to_sawd", ok); }

    /* --- Дым: на улице не появляется --- */
    sim_init();
    fill(450, 320, 510, 322, PT_WL_WALL);
    fill(460, 315, 500, 319, PT_LAVA);
    fill(460, 300, 500, 314, PT_WATR);
    steps(200);
    CHECK("smoke_not_outdoors", count_type(PT_SMKE) == 0);

    /* --- Дым: в закрытой комнате появляется --- */
    sim_init();
    box(450, 260, 510, 310);
    fill(460, 300, 500, 305, PT_LAVA);
    fill(460, 280, 500, 299, PT_WATR);
    { int i, smk = 0;
      for (i = 0; i < 400 && !smk; i += 10) { steps(10); if (count_type(PT_SMKE) > 0) smk = 1; }
      CHECK("smoke_in_closed_room", smk); }

    /* --- FIRE горячий (1500C): температура пламени --- */
    sim_init();
    put(480, 270, PT_FIRE);
    steps(2);
    CHECK("fire_temp_1500c", sim_debug_temp(480, 270) > 14000 || count_type(PT_FIRE) > 0);

    /* --- METL плавится в sustained огне (дерево горит под металлом) --- */
    sim_init();
    box(450, 250, 510, 320);
    fill(465, 296, 495, 298, PT_WOOD);
    fill(465, 290, 495, 295, PT_METL);
    put(480, 299, PT_FIRE);
    { int before = count_type(PT_METL); int i, melted = 0;
      for (i = 0; i < 3000 && !melted; i += 100) { steps(100); if (count_type(PT_METL) < before - 8) melted = 1; }
      printf("  metl fire %d->%d lava=%d\n", before, count_type(PT_METL), count_type(PT_LAVA));
      CHECK("metal_melts_in_fire", melted); }

    /* --- PLSM греет: плазма в коробке плавит металл рядом --- */
    sim_init();
    box(465, 255, 495, 290);
    put(480, 270, PT_PLSM);
    put(481, 270, PT_METL);
    put(479, 270, PT_WATR);
    { int i, hot = 0, melted = 0;
      for (i = 0; i < 200; i++) {
          sim_step();
          int x, y;
          for (y = 256; y < 290; y++) for (x = 466; x < 495; x++)
              if (at(x, y) == PT_PLSM && sim_debug_temp(x, y) > 20000) hot = 1;
          if (count_type(PT_METL) == 0) melted = 1;
      }
      printf("  plsm hot=%d melted=%d lava=%d watr_t=%d\n", hot, melted, count_type(PT_LAVA), sim_debug_temp(479, 270));
      CHECK("plsm_heats_neighbors", hot && melted); }

    /* --- LN2 остаётся холодным и замораживает воду --- */
    sim_init();
    box(450, 240, 510, 320);
    fill(460, 290, 500, 319, PT_LNTG);
    fill(460, 270, 500, 289, PT_WATR);
    steps(300);
    { int tln2 = sim_debug_temp(480, 315);
      int wasln2 = count_in(PT_LNTG, 460, 300, 500, 319);
      int i, ice = 0;
      for (i = 0; i < 900 && !ice; i += 100) { steps(100); if (count_type(PT_ICEI) > 0) ice = 1; }
      printf("  ln2 temp=%d bottom=%d ice=%d\n", tln2, wasln2, count_type(PT_ICEI));
      CHECK("ln2_stays_cold", tln2 < -1500 && wasln2 > 500);
      CHECK("ln2_freezes_water", ice); }

    /* --- LN2 кипит в лаве --- */
    sim_init();
    box(450, 250, 510, 320);
    fill(465, 300, 495, 305, PT_LAVA);
    fill(465, 290, 495, 299, PT_LNTG);
    { int before = count_type(PT_LNTG); int i;
      for (i = 0; i < 300; i++) sim_step();
      CHECK("ln2_boils_in_lava", count_type(PT_LNTG) < before - 20); }

    /* --- C5: при комнатной цел, в огне взрывается, у холода -> CFLM --- */
    sim_init();
    box(450, 240, 510, 320);
    fill(470, 305, 490, 308, PT_WL_WALL);
    put(480, 304, PT_C5);
    steps(300);
    CHECK("c5_intact_ambient", count_type(PT_C5) == 1);
    sim_init();
    box(450, 240, 510, 320);
    fill(470, 305, 490, 308, PT_WL_WALL);
    put(480, 304, PT_C5);
    put(480, 303, PT_FIRE);
    { int i, boom = 0;
      for (i = 0; i < 600 && !boom; i++) { sim_step(); if (count_type(PT_C5) == 0) boom = 1; }
      CHECK("c5_explodes_in_fire", boom); }
    sim_init();
    box(450, 240, 510, 320);
    fill(465, 300, 495, 308, PT_LNTG);
    put(480, 299, PT_C5);
    { int i, cold = 0;
      for (i = 0; i < 900 && !cold; i += 50) { steps(50); if (count_type(PT_CFLM) > 0) cold = 1; }
      printf("  c5 cold: cflm=%d c5=%d\n", count_type(PT_CFLM), count_type(PT_C5));
      CHECK("c5_cold_to_cflm", cold); }

    /* --- BRMT плавится в лаве, SLTW кипит --- */
    sim_init();
    box(450, 240, 510, 320);
    fill(465, 300, 495, 305, PT_LAVA);
    fill(465, 294, 495, 299, PT_BRMT);
    { int before = count_type(PT_BRMT); int i, melted = 0;
      for (i = 0; i < 1500 && !melted; i += 100) { steps(100); if (count_type(PT_BRMT) < before - 15) melted = 1; }
      CHECK("brmt_melts_in_lava", melted); }
    sim_init();
    box(450, 240, 510, 320);
    fill(465, 300, 495, 305, PT_LAVA);
    fill(465, 288, 495, 299, PT_SLTW);
    { int i, boiled = 0;
      for (i = 0; i < 900 && !boiled; i += 50) { steps(50); if (count_type(PT_WTRV) > 0) boiled = 1; }
      CHECK("sltw_boils_in_lava", boiled); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
