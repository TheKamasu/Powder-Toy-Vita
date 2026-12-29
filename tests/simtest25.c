/* Хост-тесты v30-e: GLAS/QRTZ/SLCN/TUNG/AMTR/DEST/DMG/LIGH/ANAR/EXOT/SING/VIBR/SOAP.
 * Сборка: gcc -O2 -std=gnu11 -I/home/user -I/home/user/tests/vitastub -o /tmp/simtest25 simtest25.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static double centroid_y(int t) { double sy = 0; int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) { sy += y; n++; } return n ? sy / n : 0; }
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

    /* --- GLAS: скачок давления -> BGLA --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 250, PT_GLAS);
    sim_step(); /* prev-press записан (pv=0) */
    set_pv_rect(470, 240, 490, 250, 500);
    steps(3);
    CHECK("glas_shatter_pv", count_type(PT_BGLA) > 0);

    /* --- GLAS: плавный рост давления не бьёт укреплённое стекло.
     * Обычное стекло (strength 16 = скачок pv на 3) на целочисленной pv-сетке
     * ложно срабатывает от шума воздушной диффузии при форсинге - проверяем
     * плавность на strength=216 (life 24000). --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 250, PT_GLAS);
    { int x, y; for (y = 240; y <= 250; y++) for (x = 470; x <= 490; x++) mut(x, y)->life = 24000; }
    sim_step();
    { int p; for (p = 0; p <= 120; p += 1) { for (i = 0; i < 2; i++) { set_pv_rect(470, 240, 490, 250, p); sim_step(); } } }
    CHECK("glas_gradual_ok", count_type(PT_BGLA) == 0 && count_type(PT_GLAS) > 100);

    /* --- QRTZ: скачок давления -> PQRT --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 250, PT_QRTZ);
    sim_step();
    set_pv_rect(470, 240, 490, 250, 1000);
    steps(3);
    CHECK("qrtz_shatter_pqrt", count_type(PT_PQRT) > 0);

    /* --- QRTZ растёт, зарядившись от SLTW --- */
    sim_init(); box(440, 215, 520, 265);
    fill(450, 258, 510, 264, PT_QRTZ); fill(450, 250, 510, 257, PT_SLTW);
    { int q0 = count_type(PT_QRTZ);
      ok = 0; for (i = 0; i < 3000 && !ok; i++) { sim_step(); if (count_type(PT_QRTZ) > q0) ok = 1; }
      printf("  qrtz %d->%d\n", q0, count_type(PT_QRTZ));
      CHECK("qrtz_grows_sltw", ok); }

    /* --- SLCN ловит искру на расстоянии 4 --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_SLCN); put(484, 240, PT_SPRK); mut(484, 240)->life = 2;
    sim_step();
    CHECK("slcn_catches_spark4", at(480, 240) == PT_SPRK && mut(480, 240)->ctype == PT_SLCN);

    /* --- горячий TUNG + O2 -> FIRE/LAVA --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 470, 250, PT_TUNG); fill(471, 240, 490, 250, PT_O2);
    ok = 0; for (i = 0; i < 600 && !ok; i++) { set_temp_rect(460, 240, 470, 250, 28000); sim_step(); if (count_in(PT_LAVA, 458, 238, 492, 252) + count_in(PT_FIRE, 458, 238, 492, 252) > 0) ok = 1; }
    CHECK("tung_o2_splode", ok);

    /* --- TUNG: шок давления -> BRMT(TUNG) --- */
    sim_init(); box(455, 220, 505, 260);
    fill(470, 240, 490, 250, PT_TUNG);
    sim_step();
    set_pv_rect(470, 240, 490, 250, 100);
    steps(3);
    { int found = 0, x, y; for (y = 238; y <= 252 && !found; y++) for (x = 468; x <= 492 && !found; x++) if (at(x, y) == PT_BRMT && mut(x, y)->ctype == PT_TUNG) found = 1;
      CHECK("tung_shatter_brmt", found); }

    /* --- AMTR аннигилирует и гибнет --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 510, 255, PT_WOOD); put(480, 249, PT_AMTR); mut(480, 249)->life = 0;
    { int w0 = count_type(PT_WOOD);
      ok = 0; for (i = 0; i < 300 && !ok; i++) { sim_step(); if (count_type(PT_AMTR) == 0) ok = 1; }
      printf("  amtr wood %d->%d gone=%d\n", w0, count_type(PT_WOOD), ok);
      CHECK("amtr_annihilates", ok && count_type(PT_WOOD) < w0); }

    /* --- DEST уничтожает соседей --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 510, 255, PT_WOOD); put(480, 249, PT_DEST);
    { int w0 = count_type(PT_WOOD); steps(600);
      printf("  dest wood %d->%d\n", w0, count_type(PT_WOOD));
      CHECK("dest_kills", count_type(PT_WOOD) < w0 - 3); }

    /* --- DEST + PLUT -> NEUT --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 490, 250, PT_PLUT); put(491, 245, PT_DEST);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (count_type(PT_NEUT) > 0) ok = 1; }
    CHECK("dest_plut_neut", ok);

    /* --- DMG взрывается в WOOD -> SAWD --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 250, 510, 260, PT_WOOD); put(480, 230, PT_DMG);
    ok = 0; for (i = 0; i < 300 && !ok; i++) { sim_step(); if (count_type(PT_SAWD) > 0) ok = 1; }
    CHECK("dmg_blast_sawd", ok);

    /* --- LIGH поджигает WOOD --- */
    sim_init(); box(440, 220, 520, 265);
    fill(450, 240, 480, 250, PT_WOOD);
    ok = 0; for (i = 0; i < 300 && !ok; i++) {
        if (count_type(PT_LIGH) == 0) { fill(481, 240, 485, 245, PT_LIGH); set_temp_rect(481, 240, 485, 245, 9000); }
        sim_step();
        if (count_type(PT_FIRE) > 0) ok = 1;
    }
    CHECK("ligh_ignites", ok);

    /* --- LIGH затухает --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 240, PT_LIGH);
    steps(20);
    CHECK("ligh_decays", count_type(PT_LIGH) == 0);

    /* --- ANAR + CFLM -> CFLM --- */
    sim_init(); box(455, 220, 505, 260);
    put(480, 240, PT_ANAR); put(481, 240, PT_CFLM);
    ok = 0; for (i = 0; i < 120 && !ok; i++) { sim_step(); if (at(480, 240) == PT_CFLM) ok = 1; }
    CHECK("anar_cflm", ok);

    /* --- EXOT + LAVA(TTAN) -> LAVA(VIBR), EXOT гибнет --- */
    sim_init(); box(455, 220, 505, 265);
    put(479, 264, PT_WL_WALL); put(480, 264, PT_WL_WALL); put(481, 264, PT_WL_WALL);
    put(479, 263, PT_WL_WALL); put(481, 263, PT_WL_WALL); put(479, 262, PT_WL_WALL); put(481, 262, PT_WL_WALL);
    put(480, 263, PT_LAVA); mut(480, 263)->ctype = PT_TTAN;
    put(480, 262, PT_EXOT);
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (at(480, 263) == PT_LAVA && mut(480, 263)->ctype == PT_VIBR) ok = 1; }
    CHECK("exot_lava_vibr", ok);

    /* --- заряженный EXOT (life=1500) становится типом соседа --- */
    sim_init(); box(440, 220, 520, 265);
    fill(460, 240, 490, 250, PT_WOOD); put(480, 251, PT_EXOT); mut(480, 251)->life = 1500;
    ok = 0; for (i = 0; i < 900 && !ok; i++) { sim_step(); if (at(480, 251) == PT_WOOD) ok = 1; }
    CHECK("exot_supercharge", ok);

    /* --- SING поглощает газ и взрывается по таймеру --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 242, PT_SING); fill(450, 230, 510, 255, PT_GAS);
    { int g0 = count_type(PT_GAS); steps(60);
      int g1 = count_type(PT_GAS), s1 = count_type(PT_SING);
      printf("  sing gas %d->%d sing=%d\n", g0, g1, s1);
      CHECK("sing_eats_gas", s1 > 0 && g1 < g0); }
    { int gone = 0; for (i = 0; i < 800 && !gone; i++) { sim_step(); if (count_type(PT_SING) == 0) gone = 1; }
      CHECK("sing_pops", gone); }

    /* --- VIBR заряжается и взрывается в EXOT --- */
    sim_init(); box(440, 220, 520, 265);
    put(480, 245, PT_VIBR);
    ok = 0; for (i = 0; i < 4000 && !ok; i++) { sim_debug_set_temp(480, 245, 3000); sim_step(); if (count_type(PT_EXOT) > 0) ok = 1; }
    CHECK("vibr_becomes_exot", ok);

    /* --- SOAP: давление надувает пузырь (всплывает) --- */
    sim_init(); box(440, 200, 520, 265);
    fill(460, 250, 500, 260, PT_SOAP);
    { double y0 = centroid_y(PT_SOAP), y1;
      for (i = 0; i < 60; i++) { set_pv_rect(460, 250, 500, 260, 100); sim_step(); }
      y1 = centroid_y(PT_SOAP);
      printf("  soap centroid %.1f->%.1f\n", y0, y1);
      CHECK("soap_bubble_rises", y1 < y0 - 2); }

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
