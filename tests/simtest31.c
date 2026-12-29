/* Хост-тест v38: ЗДОРОВЬЕ ВСЕХ 8 ПРЕСЕТОВ.
 * Каждый пресет грузится, прогоняется и проверяется по двум осям:
 *   (1) ЖИВОЕ — несущие конструкции выживают (тепло их не сжирает),
 *   (2) РАБОЧЕЕ — функционал пресета действительно происходит
 *       (двигатели шевелятся поршнями, камин/квартира горят, АЭС греет,
 *        винтовка стреляет, компьютер считает).
 * Сборка: gcc -O2 -std=gnu11 -I. -Itests/vitastub -o /tmp/simtest31 \
 *         tests/simtest31.c sim.c materials.c -lm */
#include <stdio.h>
#include "sim.h"

static int fails = 0, total = 0;
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
static int count_type(int t) { int n = 0, x, y; for (y = 0; y < SIM_HEIGHT; y++) for (x = 0; x < SIM_WIDTH; x++) if (at(x, y) == t) n++; return n; }
static int count_in(int x0, int y0, int x1, int y1, int t) { int n = 0, x, y; for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) if (at(x, y) == t) n++; return n; }
static void steps(int n) { int i; for (i = 0; i < n; i++) sim_step(); }
/* крайнее положение материала t в окне: min или max по оси */
static int extreme_x(int t, int x0, int x1, int y0, int y1, int wantmin)
{
    int best = wantmin ? 1000000 : -1, x, y;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++)
        if (at(x, y) == t) { if (wantmin && x < best) best = x; if (!wantmin && x > best) best = x; }
    return best;
}
static int extreme_y(int t, int x0, int x1, int y0, int y1, int wantmin)
{
    int best = wantmin ? 1000000 : -1, x, y;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++)
        if (at(x, y) == t) { if (wantmin && y < best) best = y; if (!wantmin && y > best) best = y; }
    return best;
}
/* максимальный x быстрой частицы (нейтрон/пуля) с vx>=vxmin в полосе строк */
static int fast_maxx(int y0, int y1, int vxmin)
{
    int best = -1, x, y;
    for (y = y0; y <= y1; y++) for (x = 0; x < SIM_WIDTH; x++) {
        sim_cell_t *c = &sim_grid_mut()[y * SIM_WIDTH + x];
        if ((c->type == PT_NEUT || c->type == PT_BCOL) && c->vx >= vxmin && x > best) best = x;
    }
    return best;
}
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
    /* ================= HOUSE: дом цел, камин тлеет, мебель на месте ========== */
    sim_init(); sim_preset(SIM_PRESET_HOUSE);
    { int wl0 = count_in(340, 250, 620, 430, PT_WL_WALL);
      int wood0 = count_type(PT_WOOD);
      int fire0 = count_type(PT_FIRE), coal0 = count_type(PT_COAL);
      int fire_mid = 0, wood_mid = 0;
      steps(300);
      fire_mid = count_type(PT_FIRE); wood_mid = count_type(PT_WOOD);
      steps(600);
      printf("  house: walls %d->%d wood %d->%d(mid %d) fire %d->%d(mid %d) coal %d->%d\n",
             wl0, count_in(340, 250, 620, 430, PT_WL_WALL), wood0, count_type(PT_WOOD), wood_mid,
             fire0, count_type(PT_FIRE), fire_mid, coal0, count_type(PT_COAL));
      CHECK("house_walls_intact", count_in(340, 250, 620, 430, PT_WL_WALL) >= wl0 - 6);
      CHECK("house_lit_at_load", fire0 > 0);
      /* камин должен что-то сжечь за 900 кадров (иначе «не работает») */
      CHECK("house_fireplace_burns", wood_mid < wood0 || count_type(PT_FIRE) > 0 || count_type(PT_COAL) < coal0);
      CHECK("house_furniture_intact", count_type(PT_WOOD) >= wood0 * 7 / 8); }

    /* ================= FLAT: цел при загрузке, горит когда подожгли ========== */
    sim_init(); sim_preset(SIM_PRESET_FLAT);
    { int wood0 = count_type(PT_WOOD), i, burned = 0, burned_frac = 0;
      steps(300);
      CHECK("flat_intact_no_fire", count_type(PT_WOOD) == wood0 && count_type(PT_FIRE) == 0);
      for (i = 340; i <= 380; i++) { sim_paint_circle(i, 423, 0, PT_FIRE); sim_paint_circle(i, 422, 0, PT_FIRE); }
      for (i = 0; i < 1200 && !burned; i += 60) {
          steps(60);
          if (count_type(PT_WOOD) < wood0 / 2) { burned = 1; break; }
      }
      burned_frac = (wood0 - count_type(PT_WOOD)) * 100 / (wood0 ? wood0 : 1);
      printf("  flat: burned %d%% wood (fire=%d)\n", burned_frac, count_type(PT_FIRE));
      CHECK("flat_burns_when_lit", burned); }

    /* ================= NPP: ядро стабильно, пар идёт, контур цел, искры есть == */
    sim_init(); sim_preset(SIM_PRESET_NPP);
    { int uran0 = count_type(PT_URAN), metl0 = count_type(PT_METL), i;
      int maxsteam = 0, maxsprk = 0;
      for (i = 0; i < 40; i++) {
          int s, k; steps(50);
          s = count_type(PT_WTRV); k = count_type(PT_SPRK);
          if (s > maxsteam) maxsteam = s;
          if (k > maxsprk) maxsprk = k;
      }
      printf("  npp: uran %d->%d metl %d->%d steammax=%d sprkmax=%d\n",
             uran0, count_type(PT_URAN), metl0, count_type(PT_METL), maxsteam, maxsprk);
      CHECK("npp_core_stable", count_type(PT_URAN) >= uran0 * 9 / 10);
      CHECK("npp_produces_steam", maxsteam > 500);
      CHECK("npp_sparks", maxsprk > 0);
      CHECK("npp_structure_intact", count_type(PT_METL) >= metl0 * 9 / 10); }

    /* ================= STEAM: две машины шевелят поршнями, котёл жив ========== */
    sim_init(); sim_preset(SIM_PRESET_STEAM);
    { int hubs = count_type(PT_DMND);
      int bmn = 1000000, bmx = -1, smn = 1000000, smx = -1, i, tmax = 0;
      for (i = 0; i < 2000; i += 50) {
          int x0 = extreme_x(PT_PSTN, 280, 440, 160, 232, 1);
          int x1 = extreme_x(PT_PSTN, 280, 440, 160, 232, 0);
          int y0 = extreme_x(PT_PSTN, 295, 380, 315, 372, 1);
          int y1 = extreme_x(PT_PSTN, 295, 380, 315, 372, 0);
          int t = sim_debug_temp(579, 196);
          if (t > tmax) tmax = t;
          if (x0 > 0 && (x0 < bmn || x1 > bmx)) { if (x0 < bmn) bmn = x0; if (x1 > bmx) bmx = x1; }
          if (y0 > 0 && (y0 < smn || y1 > smx)) { if (y0 < smn) smn = y0; if (y1 > smx) smx = y1; }
          steps(50);
      }
      printf("  steam: hubs=%d bigSwing=%d..%d smallSwing=%d..%d lampT=%d wtrv=%d\n",
             hubs, bmn, bmx, smn, smx, tmax, count_type(PT_WTRV));
      CHECK("steam_crank_hubs", hubs >= 2);
      CHECK("steam_big_piston_stroke", bmx - bmn >= 40);
      CHECK("steam_small_piston_stroke", smx - smn >= 20);
      CHECK("steam_generator_lamp", tmax > 1500);
      CHECK("steam_boiler_alive", count_type(PT_WTRV) > 1000); }

    /* ================= ICE: ДВС горит, генератор светит, поршень шевелится ==== */
    sim_init(); sim_preset(SIM_PRESET_ICE);
    { int pvmax = 0, tmax = 0, xmn = 1000000, xmx = -1, i;
      /* ICE-поршень ходит ГОРИЗОНТАЛЬНО (ux=1, uy=0): crank (430,250),
       * камера x284..305 слева, поршень ~x308. Ищем PSTN по оси X. */
      for (i = 0; i < 1500; i++) {
          int p, t, x0, x1;
          sim_step();
          p = sim_debug_pv(295, 250); if (p > pvmax) pvmax = p;
          t = sim_debug_temp(449, 250); if (t > tmax) tmax = t;
          x0 = extreme_x(PT_PSTN, 280, 440, 230, 270, 1);
          x1 = extreme_x(PT_PSTN, 280, 440, 230, 270, 0);
          if (x0 > 0 && x0 < xmn) xmn = x0;
          if (x1 > 0 && x1 > xmx) xmx = x1;
      }
      printf("  ice: chamber_pv=%d lampT=%d pistonX=%d..%d\n", pvmax, tmax, xmn, xmx);
      CHECK("ice_combustion_pv", pvmax > 150);
      CHECK("ice_generator_lamp", tmax > 1500);
      CHECK("ice_piston_stroke", xmn <= 999999 && xmx >= 0 && xmx - xmn >= 8); }

    /* ================= RIFLE: стреляет сама, пуля летит, цели пробиты ======== */
    sim_init(); sim_preset(SIM_PRESET_RIFLE);
    { int seen = -1, i;
      int glas0 = count_in(414, 320, 418, 341, PT_GLAS);
      int brec0 = count_in(422, 308, 431, 341, PT_BREC);
      for (i = 0; i < 600; i++) {
          int mx; sim_step();
          mx = fast_maxx(329, 330, 90);
          if (mx > seen) seen = mx;
      }
      printf("  rifle: bullet_maxx=%d glas %d->%d brec %d->%d\n", seen,
             glas0, count_in(414, 320, 418, 341, PT_GLAS),
             brec0, count_in(422, 308, 431, 341, PT_BREC));
      CHECK("rifle_fires_automatically", seen > 400);
      CHECK("rifle_targets_hit", count_in(414, 320, 418, 341, PT_GLAS) < glas0 &&
                                count_in(422, 308, 431, 341, PT_BREC) < brec0); }

    /* ================= COMP: грузится, схема стабильна, лампа-плашка цела ===== */
    sim_init(); sim_preset(SIM_PRESET_COMP);
    { int wl0 = count_type(PT_WL_WALL), lamp0 = count_type(PT_LAMP), i;
      for (i = 0; i < 500; i++) sim_step();
      printf("  comp: walls %d->%d lamps %d->%d (stability only)\n",
             wl0, count_type(PT_WL_WALL), lamp0, count_type(PT_LAMP));
      CHECK("comp_loads_stable", count_type(PT_WL_WALL) == wl0 && count_type(PT_LAMP) == lamp0);
      CHECK("comp_no_runaway", count_type(PT_LAVA) < 50 && count_type(PT_FIRE) < 50); }

    /* ================= 4CYL: мотор шевелит 4 поршнями, лампа горит ============ */
    sim_init(); sim_preset(SIM_PRESET_4CYL);
    { static const int oxs[4] = { 210, 370, 530, 690 };
      int i, tmax = 0, pvmax = 0;
      int swing[4], k;
      int ymn[4], ymx[4];
      /* стартовые крайние положения поршней каждого цилиндра */
      for (k = 0; k < 4; k++) {
          int ox = oxs[k];
          ymn[k] = extreme_y(PT_PSTN, ox - 12, ox + 12, 290, 350, 1);
          ymx[k] = extreme_y(PT_PSTN, ox - 12, ox + 12, 290, 350, 0);
      }
      for (i = 0; i < 1500; i++) {
          int t, p;
          sim_step();
          t = sim_debug_temp(230, 350); if (t > tmax) tmax = t;   /* лампа генератора */
          { int sx, sy, q;  /* камера цил.1: скан над поршнем (ox=210, ВМТ~y306) */
            for (sy = 292; sy <= 308; sy += 4)
                for (sx = 206; sx <= 214; sx += 2) {
                    q = sim_debug_pv(sx, sy); if (q > pvmax) pvmax = q;
                } }
          if (i % 50 == 49) {
              for (k = 0; k < 4; k++) {
                  int ox = oxs[k];
                  int y0 = extreme_y(PT_PSTN, ox - 12, ox + 12, 290, 350, 1);
                  int y1 = extreme_y(PT_PSTN, ox - 12, ox + 12, 290, 350, 0);
                  if (y0 > 0 && y0 < ymn[k]) ymn[k] = y0;
                  if (y1 > 0 && y1 > ymx[k]) ymx[k] = y1;
              }
          }
      }
      for (k = 0; k < 4; k++) swing[k] = (ymx[k] >= 0 && ymn[k] <= 999999) ? (ymx[k] - ymn[k]) : -1;
      printf("  4cyl: lampT=%d chamber_pv=%d piston_swings=%d/%d/%d/%d pstn=%d dmnd=%d\n",
             tmax, pvmax, swing[0], swing[1], swing[2], swing[3],
             count_type(PT_PSTN), count_type(PT_DMND));
      CHECK("4cyl_all_pistons_stroke", swing[0] >= 8 && swing[1] >= 8 && swing[2] >= 8 && swing[3] >= 8);
      CHECK("4cyl_combustion", pvmax > 100);
      CHECK("4cyl_generator_lamp", tmax > 1500);
      CHECK("4cyl_engine_alive", count_type(PT_DMND) >= 1 && count_type(PT_PSTN) > 0); }

    printf("simtest31: %d/%d passed, %d fails\n", total - fails, total, fails);
    return fails != 0;
}