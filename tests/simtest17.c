/* Хост-тесты sim.c: регрессия v16 + сцены по баг-листу v17.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -o /tmp/simtest17 simtest17.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static double centroid_x(int t) { double sx = 0; int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) { sx += x; n++; } return n ? sx / n : 0; }
static double centroid_y(int t) { double sy = 0; int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) { sy += y; n++; } return n ? sy / n : 0; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static void box(int x0, int y0, int x1, int y1) { int x, y; for (x = x0; x <= x1; x++) { put(x, y0, PT_WL_WALL); put(x, y1, PT_WL_WALL); } for (y = y0; y <= y1; y++) { put(x0, y, PT_WL_WALL); put(x1, y, PT_WL_WALL); } }
static void fill(int x0, int y0, int x1, int y1, int t) { int x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(x, y, t); }
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    /* --- регрессия basics --- */
    sim_init(); put(480, 100, PT_SAND); steps(600);
    CHECK("sand_falls", count_in(PT_SAND, 470, 400, 490, 543) > 0);

    sim_init(); box(460, 90, 500, 130); fill(465, 95, 495, 100, PT_SNOW); fill(465, 125, 495, 127, PT_FIRE); steps(600);
    CHECK("snow_melts_in_box", count_type(PT_WATR) > 0 && count_type(PT_SNOW) < 186);

    sim_init(); box(460, 90, 500, 130); fill(465, 95, 495, 110, PT_WOOD); put(480, 115, PT_FIRE); steps(400);
    CHECK("wood_ignites", count_type(PT_FIRE) > 0 || count_type(PT_WOOD) < 16 * 16);

    sim_init(); box(440, 140, 520, 220); fill(465, 190, 495, 205, PT_GUNP); put(480, 189, PT_FIRE); steps(150);
    CHECK("gunpowder_explodes", count_type(PT_GUNP) == 0);

    sim_init(); put(480, 100, PT_NEUT); steps(30);
    CHECK("neutron_moves_alive", count_type(PT_NEUT) == 1);

    sim_init(); box(460, 90, 500, 130); fill(470, 100, 490, 115, PT_URAN); steps(300);
    CHECK("uranium_no_emission", count_type(PT_NEUT) == 0 && count_type(PT_URAN) == 21 * 16);

    sim_init(); box(440, 200, 520, 280); fill(460, 240, 500, 270, PT_LAVA); fill(460, 210, 500, 230, PT_WATR); steps(60);
    CHECK("lava_water", count_type(PT_SMKE) + count_type(PT_STNE) > 0);

    sim_init(); box(440, 200, 520, 280); fill(460, 250, 500, 265, PT_OIL); put(480, 249, PT_FIRE); steps(300);
    CHECK("oil_burns", count_type(PT_OIL) < 41 * 16);

    sim_init(); box(440, 200, 520, 280); fill(460, 265, 500, 272, PT_WOOD); fill(465, 250, 495, 262, PT_ACID); steps(900);
    CHECK("acid_eats", count_type(PT_WOOD) < 41 * 8);

    /* эталон: ICEI при 22C тает за ~117 кадров (релаксация к комнатной) */
    sim_init(); put(480, 100, PT_ICEI); steps(100);
    { int y; int found = 0; for (y = 0; y < SIM_HEIGHT; y++) if (at(480, y) == PT_ICEI) found = 1;
      CHECK("ice_persists_in_air", found); }
    steps(200);
    { int y; int found = 0; for (y = 0; y < SIM_HEIGHT; y++) if (at(480, y) == PT_ICEI) found = 1;
      CHECK("ice_melts_eventually", !found); }

    sim_init(); box(440, 200, 520, 320); fill(460, 300, 500, 310, PT_OIL); fill(460, 220, 500, 240, PT_WATR); steps(600);
    CHECK("water_sinks_through_oil", centroid_y(PT_WATR) > centroid_y(PT_OIL));

    /* --- баг 1: искра не уничтожает проводник --- */
    sim_init(); fill(470, 200, 490, 200, PT_METL); put(469, 200, PT_SPRK);
    { int seen = 0, i; for (i = 0; i < 30 && !seen; i++) { steps(1); if (count_in(PT_SPRK, 470, 199, 490, 201) > 0) seen = 1; }
      CHECK("spark_visible_in_wire", seen); }
    steps(400);
    CHECK("spark_preserves_metal", count_type(PT_METL) == 21 && count_type(PT_SPRK) == 0);

    /* --- баг 2: металл плавится в лаве; тепло сквозь толстую пластину --- */
    sim_init(); box(440, 180, 520, 300); fill(460, 260, 500, 280, PT_LAVA); fill(460, 250, 500, 259, PT_METL); fill(460, 241, 500, 249, PT_WAX); steps(300);
    CHECK("metal_melts_in_lava", count_type(PT_METL) < 410);
    CHECK("heat_through_metal_melts_wax", count_type(PT_WAX) < 369);

    /* --- поршень на паре --- */
    sim_init();
    { int y; for (y = 285; y <= 302; y++) { put(299, y, PT_WL_WALL); put(301, y, PT_WL_WALL); } }
    { int x; for (x = 295; x <= 305; x++) put(x, 302, PT_WL_WALL); }
    put(300, 301, PT_LAVA); put(300, 300, PT_WATR); put(300, 299, PT_WATR);
    put(300, 296, PT_PSTN); put(300, 297, PT_PSTN); put(300, 298, PT_PSTN);
    steps(600);
    { int y, top = 999; for (y = 0; y <= 302; y++) if (at(300, y) == PT_PSTN) { top = y; break; }
      printf("  piston top=%d (was 296)\n", top);
      CHECK("steam_piston_rises", top < 296); }

    /* --- баг 17: BOMB взрывается при касании --- */
    sim_init(); box(440, 200, 520, 300); fill(460, 270, 500, 290, PT_SAND); put(480, 269, PT_BOMB); steps(120);
    CHECK("bomb_touch_explodes", count_type(PT_BOMB) == 0 && count_type(PT_SAND) < 41 * 21);

    /* --- баг 19: C-4 детонирует от огня --- */
    sim_init(); box(440, 200, 520, 300); fill(465, 240, 495, 260, PT_PLEX); fill(465, 261, 495, 268, PT_LAVA); steps(200);
    CHECK("c4_detonates_from_fire", count_type(PT_PLEX) == 0);

    /* --- баг 18: C5 работает --- */
    sim_init(); box(440, 200, 520, 300); fill(465, 240, 495, 255, PT_C5); fill(465, 256, 495, 263, PT_LAVA); steps(200);
    CHECK("c5_explodes_from_fire", count_type(PT_C5) == 0);

    /* --- баг 15: FIRW от искры --- */
    sim_init(); box(440, 200, 520, 300); fill(465, 260, 495, 275, PT_FIRW); put(480, 259, PT_SPRK); steps(300);
    CHECK("firw_ignites_from_spark", count_type(PT_FIRW) < 31 * 16 / 2);

    /* --- баг 11: FAN сдувает газ --- */
    sim_init(); fill(470, 100, 470, 130, PT_WL_FAN); fill(471, 105, 490, 125, PT_O2);
    { double c0 = centroid_x(PT_O2); steps(60);
      printf("  fan centroid %.1f -> %.1f o2=%d\n", c0, centroid_x(PT_O2), count_type(PT_O2));
      CHECK("fan_blows_gas", centroid_x(PT_O2) > c0 + 2.0 && count_type(PT_O2) > 100); }

    /* --- баг 22: соль растворяется медленно, через SLTW --- */
    sim_init(); box(440, 200, 520, 300); fill(470, 265, 490, 273, PT_SALT); fill(460, 260, 500, 298, PT_WATR); steps(150);
    CHECK("salt_dissolves_slowly", count_type(PT_SALT) > 0 && count_type(PT_SLTW) > 0);

    /* --- баг 16: порошок падает сквозь пламя --- */
    sim_init(); box(470, 80, 490, 260); fill(472, 240, 488, 250, PT_OIL); put(480, 232, PT_FIRE); put(480, 120, PT_SAND); steps(200);
    { int y, deepest = 0; for (y = 0; y < SIM_HEIGHT; y++) if (at(480, y) == PT_SAND && y > deepest) deepest = y;
      printf("  sand deepest y=%d (fire was 232)\n", deepest);
      CHECK("powder_falls_through_fire", deepest >= 238); }

    /* --- баг 6+5: нейтрон греет воду и затухает постепенно --- */
    sim_init(); box(440, 200, 520, 320); fill(460, 220, 500, 290, PT_WATR); put(480, 250, PT_NONE); put(480, 250, PT_NEUT); steps(20);
    { int mx = 0, x, y; for (y = 210; y <= 300; y++) for (x = 450; x <= 510; x++) if (at(x, y) == PT_WATR) { int t = sim_debug_temp(x, y); if (t > mx) mx = t; }
      printf("  max water temp at 20f=%d (0.1C)\n", mx);
      CHECK("neutron_heats_water", mx > 235); }
    steps(70);
    CHECK("neutron_alive_in_water_90f", count_type(PT_NEUT) == 1);

    /* --- баг 3: ядерная цепочка затухает --- */
    sim_init(); box(440, 200, 520, 300); fill(460, 230, 500, 270, PT_PLUT); put(480, 225, PT_NEUT);
    steps(3000);
    printf("  plut left=%d neut left=%d\n", count_type(PT_PLUT), count_type(PT_NEUT));
    CHECK("plutonium_chain_ends", count_type(PT_NEUT) == 0);
    /* --- v19: поток нейтронов внутри блока делит плутоний --- */
    sim_init(); box(440, 200, 520, 300); fill(460, 230, 500, 270, PT_PLUT);
    { int i; for (i = 0; i < 12; i++) { put(465 + i * 2, 250, PT_NONE); put(465 + i * 2, 250, PT_NEUT); } }
    steps(400);
    printf("  plut stream scene: plut left=%d neut=%d\n", count_type(PT_PLUT), count_type(PT_NEUT));
    CHECK("plutonium_fissions_from_neutron", count_type(PT_PLUT) < 1681);

    /* --- v19: уран делится от нейтронов, но редко (отклонение от эталона) --- */
    sim_init(); box(440, 200, 520, 300); fill(460, 230, 500, 270, PT_URAN);
    { int i; for (i = 0; i < 20; i++) { put(465 + i, 250, PT_NONE); put(465 + i, 250, PT_NEUT); } }
    steps(900);
    printf("  uran left=%d\n", count_type(PT_URAN));
    CHECK("uranium_rare_fission", count_type(PT_URAN) < 1681 && count_type(PT_URAN) > 0);

    /* --- v19: RBDM взрывается от воды --- */
    sim_init(); box(440, 200, 520, 320); fill(460, 280, 500, 295, PT_RBDM); fill(460, 250, 500, 279, PT_WATR); steps(400);
    printf("  rbdm left=%d fire=%d\n", count_type(PT_RBDM), count_type(PT_FIRE));
    CHECK("rbdm_reacts_with_water", count_type(PT_RBDM) < 41 * 16);

    /* --- баг 8: DESL/пары бензина от искры; газ от огня --- */
    sim_init(); box(440, 200, 520, 300); fill(460, 250, 500, 270, PT_DESL); put(480, 249, PT_SPRK); steps(300);
    CHECK("desl_ignites_from_spark", count_type(PT_DESL) < 41 * 21);

    sim_init(); box(440, 200, 520, 300); fill(460, 210, 500, 240, PT_GAS); fill(465, 241, 495, 241, PT_FIRE);
    { int i, gmin = 1 << 30;
      for (i = 0; i < 200; i++) { sim_step(); int g = count_type(PT_GAS); if (g < gmin) gmin = g; }
      CHECK("gas_ignites_from_fire", gmin == 0); }

    /* --- баг 12: при горении выделяется CO2 --- */
    sim_init(); box(440, 200, 520, 300); fill(470, 260, 490, 260, PT_FIRE); steps(400);
    CHECK("burning_emits_co2", count_type(PT_CO2) > 0);

    /* --- баг 20/THND: THDR молния бьёт в металл --- */
    sim_init(); box(440, 180, 520, 240); fill(460, 198, 500, 198, PT_METL); fill(462, 190, 498, 190, PT_THDR);
    { int i, hit = 0; for (i = 0; i < 40 && !hit; i++) { sim_step(); if (count_type(PT_SPRK) > 0) hit = 1; } \
      CHECK("thunder_strikes_metal", hit); }

    /* --- коррозия: железо у воды ржавеет --- */
    sim_init(); box(440, 200, 520, 320); fill(465, 290, 495, 293, PT_IRON); fill(460, 260, 500, 298, PT_WATR); steps(3000);
    printf("  bmtl=%d iron=%d\n", count_type(PT_BMTL), count_type(PT_IRON));
    CHECK("iron_corrosion", count_type(PT_BMTL) > 0); /* эталон: IRON -> BMTL */

    /* --- v19 регрессия v18: железо твёрдое, не сыплется --- */
    sim_init(); box(440, 200, 520, 320); fill(465, 290, 495, 293, PT_IRON); steps(200);
    { int top = 999, yy; for (yy = 0; yy < SIM_HEIGHT; yy++) { int xx, found = 0; for (xx = 440; xx <= 520; xx++) if (at(xx, yy) == PT_IRON) found = 1; if (found) { top = yy; break; } }
      printf("  iron top=%d (was 290) iron=%d\n", top, count_type(PT_IRON));
      CHECK("iron_is_solid", top == 290 && count_type(PT_IRON) == 31 * 4); }

    /* --- баг 9: тепло распределяется по воде --- */
    sim_init(); box(460, 180, 500, 320); fill(465, 300, 495, 315, PT_LAVA); fill(465, 200, 495, 299, PT_WATR); steps(900);
    { int ttop = sim_debug_temp(480, 240); printf("  water y240 temp=%d\n", ttop);
      CHECK("heat_spreads_in_water", ttop > 215); }

    /* --- баг 13: пламя по углю не уползает только влево --- */
    sim_init(); box(420, 180, 540, 260); fill(440, 220, 520, 230, PT_COAL); fill(472, 215, 488, 219, PT_FIRE); steps(700);
    { int nl = count_in(PT_COAL, 440, 220, 478, 230), nr = count_in(PT_COAL, 482, 220, 520, 230);
      printf("  coal left=%d right=%d (start 39x11=429 each)\n", nl, nr);
      CHECK("coal_burns_both_sides", nl < 429 && nr < 429); }

    /* --- отмена --- */
    sim_init(); fill(470, 100, 489, 119, PT_SAND); sim_snapshot(); sim_clear();
    CHECK("undo_pre_clear", count_type(PT_SAND) == 0);
    sim_undo();
    CHECK("undo_restores", count_type(PT_SAND) == 20 * 20);

    /* --- давление (v18) --- */
    sim_init(); box(440, 200, 520, 300); fill(450, 210, 510, 290, PT_GAS); steps(120);
    printf("  pv in gas box=%d\n", sim_debug_pv(480, 250));
    CHECK("gas_builds_pressure", sim_debug_pv(480, 250) > 60);
    steps(300);
    CHECK("gas_to_oil_under_pressure", count_type(PT_OIL) > 0);

    sim_init(); box(440, 200, 520, 300); fill(465, 260, 495, 275, PT_GUNP); put(480, 259, PT_FIRE);
    { int i, peak = 0; for (i = 0; i < 200; i++) { sim_step(); int pv = sim_debug_pv(480, 265); if (pv > peak) peak = pv; }
      steps(300);
      printf("  explosion pv peak=%d later=%d\n", peak, sim_debug_pv(480, 265));
      CHECK("explosion_pressure_spike_and_decay", peak > 100 && sim_debug_pv(480, 265) < peak); }

    sim_init(); box(440, 200, 520, 320); fill(460, 280, 500, 305, PT_PLUT); fill(460, 215, 500, 275, PT_GAS);
    { int i, conv = 0; for (i = 0; i < 3000 && !conv; i++) { sim_step(); if (count_type(PT_NEUT) > 0) conv = 1; }
      printf("  plut->neut=%d pv at plut=%d (after %d frames)\n", conv, sim_debug_pv(480, 290), i);
      CHECK("plut_converts_under_pressure", conv); }

    /* поршень от газа (не только от пара) */
    sim_init();
    { int y; for (y = 285; y <= 302; y++) { put(299, y, PT_WL_WALL); put(301, y, PT_WL_WALL); } }
    { int x; for (x = 295; x <= 305; x++) put(x, 302, PT_WL_WALL); }
    put(300, 301, PT_GAS); put(300, 300, PT_GAS); put(300, 299, PT_GAS);
    put(300, 296, PT_PSTN); put(300, 297, PT_PSTN); put(300, 298, PT_PSTN);
    steps(400);
    { int y, top = 999; for (y = 0; y <= 302; y++) if (at(300, y) == PT_PSTN) { top = y; break; }
      printf("  gas piston top=%d (was 296) pv=%d\n", top, sim_debug_pv(300, 298));
      CHECK("gas_piston_rises", top < 296); }

    /* --- v20: undo после шагов симуляции --- */
    sim_init(); box(440, 200, 520, 320); fill(470, 300, 490, 303, PT_SAND);
    { int before = count_type(PT_SAND); sim_snapshot(); fill(460, 260, 500, 263, PT_SAND); steps(60); sim_undo();
      printf("  undo sand before=%d after=%d\n", before, count_type(PT_SAND));
      CHECK("undo_after_steps", count_type(PT_SAND) == before); }

    /* --- v20: THDR падает вниз и бьёт током в металл --- */
    sim_init(); box(440, 80, 520, 330); fill(460, 250, 500, 253, PT_METL); fill(475, 100, 485, 100, PT_THDR); steps(15);
    { int ty = -1, yy; for (yy = 0; yy < SIM_HEIGHT; yy++) { int xx, f = 0; for (xx = 440; xx <= 520; xx++) if (at(xx, yy) == PT_THDR) f = 1; if (f) { ty = yy; break; } }
      printf("  thdr topmost y after 15f=%d (start 100)\n", ty);
      CHECK("thdr_falls_down", ty > 108); }
    { int i, hit = 0; for (i = 0; i < 200 && !hit; i++) { steps(1); if (count_type(PT_SPRK) > 0) hit = 1; }
      CHECK("thdr_sparks_metal", hit); }

    /* --- v20: вязкость - масло и кислота текут медленнее воды --- */
    { int top_w = 999, top_o = 999, top_a = 999, yy;
      sim_init(); box(440, 80, 520, 330); fill(475, 100, 485, 130, PT_WATR); steps(60);
      for (yy = 0; yy < SIM_HEIGHT; yy++) { int xx, f = 0; for (xx = 440; xx <= 520; xx++) if (at(xx, yy) == PT_WATR) f = 1; if (f) { top_w = yy; break; } }
      sim_init(); box(440, 80, 520, 330); fill(475, 100, 485, 130, PT_OIL); steps(60);
      for (yy = 0; yy < SIM_HEIGHT; yy++) { int xx, f = 0; for (xx = 440; xx <= 520; xx++) if (at(xx, yy) == PT_OIL) f = 1; if (f) { top_o = yy; break; } }
      sim_init(); box(440, 80, 520, 330); fill(475, 100, 485, 130, PT_ACID); steps(60);
      for (yy = 0; yy < SIM_HEIGHT; yy++) { int xx, f = 0; for (xx = 440; xx <= 520; xx++) if (at(xx, yy) == PT_ACID) f = 1; if (f) { top_a = yy; break; } }
      printf("  tops after 60f: water=%d oil=%d acid=%d (start 100)\n", top_w, top_o, top_a);
      CHECK("viscosity_oil_slower", top_o < top_w);
      CHECK("viscosity_acid_slower", top_a < top_w); }

    /* --- v20: сохранения в слоты, round-trip --- */
    sim_init(); box(440, 200, 520, 320); fill(460, 290, 500, 295, PT_SAND); fill(460, 250, 480, 255, PT_WATR); steps(60);
    { int ns = count_type(PT_SAND), nw = count_type(PT_WATR);
      CHECK("save_slot_writes", sim_save_slot(0) == 1 && sim_slot_exists(0));
      sim_clear();
      CHECK("load_slot_restores", sim_load_slot(0) == 1 && count_type(PT_SAND) == ns && count_type(PT_WATR) == nw);
      printf("  slot roundtrip sand=%d/%d water=%d/%d\n", count_type(PT_SAND), ns, count_type(PT_WATR), nw);
      sim_slot_delete(0); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
