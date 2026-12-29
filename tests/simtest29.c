/* Хост-тесты v34 (аудит): FUSE, DLAY, EMBR, FRZZ, сенсоры эталона, MERC-проводник.
 * Сборка: gcc -O2 -std=gnu11 -I. -Itests/vitastub -o /tmp/simtest29 tests/simtest29.c sim.c materials.c -lm */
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
static void spark_at(int x, int y, int ctype, int life)
{
    sim_cell_t *sk = mut(x, y);
    sk->type = PT_SPRK; sk->life = (int16_t)life; sk->ctype = (uint16_t)ctype;
    sk->vx = sk->vy = 0;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    int i;

    /* --- v34: FUSE горит по шнуру и превращается в PLSM --- */
    sim_init();
    box(450, 240, 510, 310);
    fill(470, 275, 477, 275, PT_FUSE);
    spark_at(468, 275, PT_NONE, 6);
    { int ok = 0;
      for (i = 0; i < 900 && !ok; i++) {
          sim_step();
          if (count_in(PT_PLSM, 465, 270, 485, 280) > 0 &&
              count_in(PT_FUSE, 465, 270, 485, 280) < 8) ok = 1;
      }
      printf("  fuse: plsm=%d fuse_left=%d frames=%d\n",
             count_in(PT_PLSM, 465, 270, 485, 280),
             count_in(PT_FUSE, 465, 270, 485, 280), i);
      CHECK("fuse_burns_along_cord", ok); }

    /* --- v34: DLAY с дефолтной температурой (4C) задерживает искру на ~4 кадра --- */
    sim_init();
    box(450, 240, 510, 310);
    put(473, 275, PT_PSCN);
    put(475, 275, PT_DLAY);
    put(477, 275, PT_NSCN);
    spark_at(473, 275, PT_PSCN, 3);
    { int ok = 0;
      for (i = 0; i < 40 && !ok; i++) { sim_step(); if (at(477, 275) == PT_SPRK) ok = 1; }
      printf("  dlay short: sparked=%d frame=%d\n", ok, i);
      CHECK("dlay_short_delay", ok); }

    /* --- v34: горячий DLAY (300C) задерживает надолго: NSCN молчит 60 кадров --- */
    sim_init();
    box(450, 240, 510, 310);
    put(473, 275, PT_PSCN);
    put(475, 275, PT_DLAY);
    put(477, 275, PT_NSCN);
    sim_debug_set_temp(475, 275, 3000);
    spark_at(473, 275, PT_PSCN, 3);
    { int bad = 0;
      for (i = 0; i < 60; i++) { sim_step(); if (at(477, 275) == PT_SPRK) bad = 1; }
      printf("  dlay hot: temp_after=%d bad=%d\n", sim_debug_temp(475, 275), bad);
      CHECK("dlay_hot_long_delay", !bad); }

    /* --- v34: EMBR падает и гаснет о твёрдое --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 280, PT_EMBR);
    steps(10);
    { int yy = -1, x, y;
      for (y = 0; y < SIM_HEIGHT; y++)
          for (x = 0; x < SIM_WIDTH; x++)
              if (at(x, y) == PT_EMBR && yy < 0) yy = y;
      printf("  embr y after 10 = %d\n", yy);
      CHECK("embr_falls", yy > 286); }
    steps(60);
    CHECK("embr_dies_on_solid", count_type(PT_EMBR) == 0);

    /* --- v34: FRZZ замораживает соседнюю воду в FRZW --- */
    sim_init();
    box(450, 240, 510, 310);
    fill(460, 304, 500, 309, PT_WATR);
    put(480, 300, PT_FRZZ);
    { int ok = 0;
      for (i = 0; i < 400 && !ok; i++) { sim_step(); if (count_type(PT_FRZW) > 0) ok = 1; }
      printf("  frzz: frzw=%d frzz_left=%d frames=%d\n", count_type(PT_FRZW), count_type(PT_FRZZ), i);
      CHECK("frzz_freezes_water", ok); }

    /* --- v34: TSNS искрит соседний проводник на горячий объект и остаётся цел --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_TSNS);
    put(481, 275, PT_METL);
    put(479, 275, PT_FIRE);
    { int ok = 0;
      for (i = 0; i < 30 && !ok; i++) { sim_step(); if (at(481, 275) == PT_SPRK) ok = 1; }
      printf("  tsns: sparked=%d tsns_intact=%d\n", ok, at(480, 275) == PT_TSNS);
      CHECK("tsns_sparks_neighbor", ok);
      CHECK("tsns_stays_intact", at(480, 275) == PT_TSNS); }

    /* --- v34: LSNS срабатывает на FIRE (life > tempC) --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_LSNS);
    put(481, 275, PT_METL);
    put(479, 275, PT_FIRE);
    { int ok = 0;
      for (i = 0; i < 30 && !ok; i++) { sim_step(); if (at(481, 275) == PT_SPRK) ok = 1; }
      printf("  lsns: sparked=%d fire_life=%d\n", ok, sim_grid()[275 * SIM_WIDTH + 479].life);
      CHECK("lsns_sparks_on_fire", ok); }

    /* --- v34: DTEC детектит заданный тип (ctype=FIRE) --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_DTEC);
    { sim_cell_t *d = mut(480, 275); d->ctype = PT_FIRE; d->vx = 2; }
    put(481, 275, PT_METL);
    put(479, 275, PT_FIRE);
    { int ok = 0;
      for (i = 0; i < 30 && !ok; i++) { sim_step(); if (at(481, 275) == PT_SPRK) ok = 1; }
      printf("  dtec: sparked=%d\n", ok);
      CHECK("dtec_detects_fire", ok); }

    /* --- v34: VSNS срабатывает на быстрый нейтрон рядом --- */
    sim_init();
    box(450, 240, 510, 310);
    put(478, 275, PT_VSNS);
    put(476, 275, PT_METL);
    { int ok = 0;
      for (i = 0; i < 40 && !ok; i++) {
          if (count_in(PT_NEUT, 470, 270, 490, 280) == 0) {
              sim_cell_t *nt = mut(480, 275);
              nt->type = PT_NEUT; nt->vx = 40; nt->vy = 0; nt->life = 400; nt->ctype = PT_NONE;
          }
          sim_step();
          if (at(476, 275) == PT_SPRK) ok = 1;
      }
      printf("  vsns: sparked=%d\n", ok);
      CHECK("vsns_sparks_on_fast_particle", ok); }

    /* --- v34: PSNS искрит при давлении выше своей температуры ---
     * PSNS по умолчанию 4C: порог pv_at > temp_grid(=40). Давление задаём
     * тест-хуком (взрыв рядом сносит и сенсор, и провод). */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 275, PT_PSNS);
    put(481, 275, PT_METL);
    { int ok = 0;
      for (i = 0; i < 30 && !ok; i++) {
          sim_debug_set_pv(480, 275, 200);
          sim_step();
          if (at(481, 275) == PT_SPRK) ok = 1;
      }
      printf("  psns: sparked=%d psns_alive=%d\n", ok, at(480, 275) == PT_PSNS);
      CHECK("psns_sparks_under_pressure", ok); }

    /* --- v34: MERC проводит искру (upstream PROP_CONDUCTS) --- */
    sim_init();
    box(450, 240, 510, 310);
    put(480, 309, PT_MERC);
    { int ok = 0, tries;
      for (tries = 0; tries < 6 && !ok; tries++) {
          spark_at(479, 309, PT_METL, 6);
          for (i = 0; i < 12; i++) {
              sim_step();
              if (at(480, 309) == PT_SPRK) ok = 1;
          }
      }
      printf("  merc: sparked=%d type=%d\n", ok, at(480, 309));
      CHECK("merc_conducts", ok); }

    printf("simtest29: %d/%d passed, %d fails\n", total - fails, total, fails);
    return fails != 0;
}
