/* Хост-тесты v26: CLNE-клонер и пресеты-сцены (PRESETS).
 * Сборка: gcc -O2 -std=gnu11 -I/home/user/tests/vitastub -I/home/user -o /tmp/simtest19 tests/simtest19.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int t, int x0, int y0, int x1, int y1) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static sim_cell_t *mut(int x, int y) { return &sim_grid_mut()[y * SIM_WIDTH + x]; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
static int extreme_x(int t, int x0, int x1, int y0, int y1, int wantmin)
{
    int best = wantmin ? 100000 : -1, x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            if (at(x, y) == t) { if (wantmin && x < best) best = x; if (!wantmin && x > best) best = x; }
    return best;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    /* --- CLNE: учит тип соседа и спавнит копии --- */
    sim_init();
    { int x, y; for (y = 290; y <= 292; y++) for (x = 450; x <= 510; x++) put(x, y, PT_WL_WALL); }
    put(480, 289, PT_CLNE);
    put(481, 289, PT_SAND); put(479, 289, PT_SAND); put(481, 288, PT_SAND);
    { int sand0 = count_type(PT_SAND), wall0 = count_type(PT_WL_WALL), i, learned = 0, grew = 0;
      for (i = 0; i < 600; i++) {
          sim_step();
          if (!learned && mut(480, 289)->ctype == PT_SAND) learned = 1;
          if (count_type(PT_SAND) > sand0 + 3) { grew = 1; break; }
      }
      printf("  clne ctype=%d sand %d->%d wall=%d\n", mut(480, 289)->ctype, sand0, count_type(PT_SAND), count_type(PT_WL_WALL));
      CHECK("clne_learns_neighbor", learned);
      CHECK("clne_spawns_copies", grew);
      CHECK("clne_keeps_walls", count_type(PT_WL_WALL) == wall0); }

    /* --- CLNE: сосед-клонер не учит --- */
    sim_init();
    { int x, y; for (y = 290; y <= 292; y++) for (x = 450; x <= 510; x++) put(x, y, PT_WL_WALL); }
    put(480, 289, PT_CLNE); put(481, 289, PT_CLNE);
    steps(60);
    CHECK("clne_ignores_cloner", mut(480, 289)->ctype == PT_NONE && mut(481, 289)->ctype == PT_NONE);

    /* --- CLNE: LAVA уносит подтип (ctype) оригинала --- */
    sim_init();
    { int x, y; for (y = 290; y <= 292; y++) for (x = 450; x <= 510; x++) put(x, y, PT_WL_WALL); }
    put(480, 289, PT_CLNE);
    { sim_cell_t *lv = mut(481, 289); lv->type = PT_LAVA; lv->ctype = PT_METL; lv->life = 0; lv->vx = lv->vy = 0; }
    { int i, learned = 0, clones = 0;
      for (i = 0; i < 300; i++) {
          int x, y, n = 0;
          sim_step();
          if (mut(480, 289)->ctype == PT_LAVA) learned = 1;
          for (y = 270; y <= 295; y++)
              for (x = 460; x <= 500; x++)
                  if (at(x, y) == PT_LAVA && mut(x, y)->ctype == PT_METL) n++;
          if (n >= 2) { clones = 1; break; }
      }
      printf("  clne lava learned=%d clones=%d\n", learned, clones);
      CHECK("clne_lava_learns", learned);
      CHECK("clne_lava_carries_ctype", clones); }

    /* --- Пресеты: HOUSE цел, камин горит при загрузке --- */
    sim_init(); sim_preset(SIM_PRESET_HOUSE);
    { int wood0 = count_type(PT_WOOD);
      int wl0 = count_in(PT_WL_WALL, 360, 250, 430, 429);
      int fire0 = count_type(PT_FIRE);
      steps(900);
      printf("  house wood %d->%d fire0=%d fire900=%d\n", wood0, count_type(PT_WOOD), fire0, count_type(PT_FIRE));
      CHECK("preset_house_lit", fire0 > 0);
      CHECK("preset_house_intact", count_type(PT_WOOD) > wood0 * 9 / 10 &&
                                   count_in(PT_WL_WALL, 360, 250, 430, 429) >= wl0 - 4); }

    /* --- Пресеты: FLAT цела сама, сгорает от огня по деревянному полу --- */
    sim_init(); sim_preset(SIM_PRESET_FLAT);
    { int wood0 = count_type(PT_WOOD), i, burned = 0;
      steps(300);
      CHECK("preset_flat_intact", count_type(PT_WOOD) == wood0 && count_type(PT_FIRE) == 0);
      /* огонь кистью по полу (пустые клетки над досками): set_cell будит тайлы,
       * прямой mut() в спящем тайле остался бы заморожен - так же и у игрока */
      for (i = 340; i <= 380; i++) { put(i, 423, PT_FIRE); put(i, 422, PT_FIRE); }
      for (i = 0; i < 900 && !burned; i += 50) {
          steps(50);
          if (count_type(PT_WOOD) < wood0 / 2) burned = 1;
      }
      printf("  flat burned wood=%d/%d fire=%d\n", count_type(PT_WOOD), wood0, count_type(PT_FIRE));
      CHECK("preset_flat_burns", burned); }

    /* --- Пресеты: NPP стабильна, бассейн парит, генератор искрит --- */
    sim_init(); sim_preset(SIM_PRESET_NPP);
    { int uran0 = count_type(PT_URAN), i, maxsteam = 0, maxsprk = 0;
      for (i = 0; i < 40; i++) {
          int s, k;
          steps(50);
          s = count_type(PT_WTRV); k = count_type(PT_SPRK);
          if (s > maxsteam) maxsteam = s;
          if (k > maxsprk) maxsprk = k;
      }
      printf("  npp uran %d->%d steammax=%d sprkmax=%d lava=%d\n", uran0, count_type(PT_URAN), maxsteam, maxsprk, count_type(PT_LAVA));
      CHECK("preset_npp_steam", maxsteam > 500);
      CHECK("preset_npp_core_stable", count_type(PT_URAN) >= uran0 * 19 / 20);
      CHECK("preset_npp_sparks", maxsprk > 0); }

    /* --- Пресеты: STEAM v27 - две машины с коленвалами работают --- */
    sim_init(); sim_preset(SIM_PRESET_STEAM);
    { int hubs = count_type(PT_DMND);
      int bmn = 100000, bmx = -1, smn = 100000, smx = -1, i;
      for (i = 0; i < 2000; i += 50) {
          int x0 = extreme_x(PT_PSTN, 280, 440, 160, 232, 1);
          int x1 = extreme_x(PT_PSTN, 280, 440, 160, 232, 0);
          int y0 = extreme_x(PT_PSTN, 295, 380, 315, 372, 1);
          int y1 = extreme_x(PT_PSTN, 295, 380, 315, 372, 0);
          if (x0 > 0 && (x0 < bmn || x1 > bmx)) { if (x0 < bmn) bmn = x0; if (x1 > bmx) bmx = x1; }
          if (y0 > 0 && (y0 < smn || y1 > smx)) { if (y0 < smn) smn = y0; if (y1 > smx) smx = y1; }
          steps(50);
      }
      printf("  steam hubs=%d bigSwing=%d..%d smallSwing=%d..%d wtrv=%d lava=%d\n", hubs,
             bmn, bmx, smn, smx, count_type(PT_WTRV), count_type(PT_LAVA));
      CHECK("preset_steam_crank_hubs", hubs >= 2);
      CHECK("preset_steam_pistons_stroke", bmx - bmn >= 40 && smx - smn >= 20);
      CHECK("preset_steam_boiler_alive", count_type(PT_WTRV) > 1000 && count_type(PT_LAVA) > 3000); }

    /* --- Пресеты: загрузка чистит сцену и отменяема через snapshot --- */
    sim_init();
    put(100, 100, PT_SAND);
    sim_snapshot(); /* контракт main.c: снимок перед пресетом */
    sim_preset(SIM_PRESET_HOUSE);
    { int house_fire = count_type(PT_FIRE);
      int replaced = (at(100, 100) == PT_NONE && house_fire > 0);
      sim_undo();
      printf("  undo after preset: sand=%d fire=%d (was %d)\n", at(100, 100), count_type(PT_FIRE), house_fire);
      CHECK("preset_replaces_scene", replaced);
      CHECK("preset_undoable", at(100, 100) == PT_SAND && count_type(PT_FIRE) == 0); }
    sim_preset(SIM_PRESET_FLAT);
    CHECK("preset_flat_no_fire", count_type(PT_FIRE) == 0 && count_type(PT_WOOD) > 1000);

    printf("TOTAL %d FAILS %d\n", total, fails);
    return fails != 0;
}
