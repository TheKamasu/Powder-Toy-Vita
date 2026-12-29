#include "sim.h"

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <stdio.h>
#ifdef __vita__
#include <psp2/kernel/threadmgr/thread.h>
#include <psp2/kernel/threadmgr/semaphore.h>
#include <psp2/io/stat.h>
#endif

/*
 * Симуляция частиц, шаг 4 ТЗ: только SAND, WATR, GAS, FIRE, WALL, NONE.
 *
 * Это УПРОЩЁННЫЙ клеточный автомат, а не порт физики TPT: в оригинале есть
 * давление воздуха, температура, скорости частиц и свойства каждого элемента
 * (Advection, AirDrag, Loss, ... в файлах элементов) - здесь их нет, см. README.
 * Правила ниже - ровно те, что заданы в ТЗ:
 *   SAND падает вниз/по диагонали, если там пусто или газ (и тонет в WATR);
 *   WATR падает и течёт в стороны; GAS поднимается и диффундирует;
 *   FIRE горит (рысканье вверх/в стороны), гаснет рядом с WATR, может
 *   поджечь соседний WOOD (сама физика WOOD не портирована - он статичен);
 *   стены (CAT_WALLS, в т.ч. PT_WL_WALL) неподвижны и блокируют всё.
 * ASH из примера ТЗ в enum оригинала нет - выдумывать материал не стал:
 * выгоревшая FIRE просто исчезает (в TPT она превращается в SMKE по
 * температурной логике, здесь эта логика не портирована).
 */

#define FIRE_LIFE_BASE 24 /* кадров жизни FIRE при появлении; упрощение, не значение TPT */
#define FIRE_LIFE_VAR  12
#define NEUT_LIFE      400 /* кадров жизни нейтрона; упрощение, не значение TPT */
#define SPRK_LIFE      8
#define SMKE_LIFE      240
#define WOOD_IGNITE_CHANCE_NUM 1
#define WOOD_IGNITE_CHANCE_DEN 20

static sim_cell_t cells[SIM_HEIGHT][SIM_WIDTH];
static uint16_t frame_id;
static uint32_t rng_state;

/* --- v11/v12/v13: тайлы активности 8x8 (960/8=120, 544/8=68 - ровно), счётчик изменений --- */
#define TILE_SHIFT 3
#define TILE_COLS (SIM_WIDTH >> TILE_SHIFT)
#define TILE_ROWS (SIM_HEIGHT >> TILE_SHIFT)
enum {
    MF_WALL = 1, MF_POWDER = 2, MF_LIQUID = 4, MF_EXPLOSIVE = 8,
    MF_CONDUCTOR = 16, MF_KEEP = 32, /* не давать тайлу уснуть: URAN/PLUT/FIRE/SPRK/SMKE/NEUT */
    MF_SWITCH = 64 /* тип идёт через большой switch в process_tiles (мимо цепочки early-if) */
};
static uint8_t mat_flags[PT_MAT_COUNT];
static int mat_flags_ready;
static uint8_t tile_active[TILE_ROWS][TILE_COLS];
static uint8_t tile_next[TILE_ROWS][TILE_COLS];
static uint8_t tile_thermal[TILE_ROWS][TILE_COLS];
static uint8_t tile_thermal_next[TILE_ROWS][TILE_COLS];
static uint8_t tile_dirty[TILE_ROWS]; /* строки тайлов, изменившиеся с прошлого кадра рендера */
/* Температура (0.1C, ambient 220) и давление pv блоками 4x4 (в десятых). */
static int16_t temp_grid[SIM_HEIGHT][SIM_WIDTH];
#define PV_W (SIM_WIDTH / 4)
#define PV_H (SIM_HEIGHT / 4)
static int16_t pv_grid[PV_H][PV_W];
/* Активные строки pv: pressure_step считаем только там, где есть что считать
 * (пустой экран - ноль работы вместо полного прохода 240x136 каждый кадр). */
static uint8_t pv_row_cur[PV_H], pv_row_next[PV_H];
static void pv_mark(int y)
{
    int ry = y >> 2;
    if ((unsigned)ry < (unsigned)PV_H)
        pv_row_next[ry] = 1;
}
static void pv_rebuild_rows(void)
{
    int x, y;
    memset(pv_row_cur, 0, sizeof(pv_row_cur));
    memset(pv_row_next, 0, sizeof(pv_row_next));
    for (y = 0; y < PV_H; y++)
        for (x = 0; x < PV_W; x++)
            if (pv_grid[y][x]) { pv_row_next[y] = 1; break; }
}

/* --- GOL-подсистема (Game of Life семейств эталона) --- */
static int gol_count;
static uint8_t gol_tile_cur[TILE_ROWS][TILE_COLS], gol_tile_next[TILE_ROWS][TILE_COLS];
static int8_t gol_out[SIM_HEIGHT][SIM_WIDTH];
static int8_t gol_cand[SIM_HEIGHT][SIM_WIDTH];
static int gol_rule_idx(mat_id_t t)
{
    return (t >= PT_GOL_GOL && t <= PT_GOL_BRAN) ? (int)(t - PT_GOL_GOL) : -1;
}
static int is_gol_type(mat_id_t t) { return gol_rule_idx(t) >= 0 || t == PT_LIFE; }
static int gol_idx_cell(const sim_cell_t *c)
{
    int ri = gol_rule_idx((mat_id_t)c->type);
    if (ri >= 0)
        return ri;
    if (c->type == PT_LIFE)
        return gol_rule_idx((mat_id_t)c->ctype);
    return -1;
}
static void gol_mark_tile(int x, int y)
{
    int tx = x >> TILE_SHIFT, ty = y >> TILE_SHIFT, ax, ay;
    for (ay = ty - 1; ay <= ty + 1; ay++) {
        if ((unsigned)ay >= (unsigned)TILE_ROWS)
            continue;
        for (ax = tx - 1; ax <= tx + 1; ax++) {
            if ((unsigned)ax >= (unsigned)TILE_COLS)
                continue;
            gol_tile_next[ay][ax] = 1;
        }
    }
}
static void gol_recount(void)
{
    int x, y;
    gol_count = 0;
    memset(gol_tile_next, 0, sizeof(gol_tile_next));
    for (y = 0; y < SIM_HEIGHT; y++)
        for (x = 0; x < SIM_WIDTH; x++)
            if (is_gol_type((mat_id_t)cells[y][x].type)) {
                gol_count++;
                gol_mark_tile(x, y);
            }
    memcpy(gol_tile_cur, gol_tile_next, sizeof(gol_tile_cur));
    memset(gol_tile_next, 0, sizeof(gol_tile_next));
}

static int pv_at(int x, int y)
{
    if ((unsigned int)x >= (unsigned int)SIM_WIDTH ||
        (unsigned int)y >= (unsigned int)SIM_HEIGHT)
        return 0;
    return pv_grid[y >> 2][x >> 2];
}
static uint32_t change_counter;
static void kill_cell(int x, int y); /* определена ниже, нужна update_fire */

uint32_t sim_change_counter(void)
{
    return change_counter;
}

/* --- Сохранения: 4 слота в файлы (ux0:data/ptvita/slotN.sav на Вите) --- */
#define SAVE_MAGIC "PTVITA01"
/* Папка слотов ux0:data/ptvita: на Вите её надо создать самим, иначе fopen
 * в подкаталог молча отказывает (сохранения выглядели неработающими). */
int sim_ensure_data_dir(void)
{
#ifdef __vita__
    int r = sceIoMkdir("ux0:data/ptvita", 0777);
    return (r == (int)0x80010011) ? 0 : r; /* 0x80010011 SCE_KERNEL_ERROR_EXIST: папка уже есть */
#else
    return 0;
#endif
}

static void slot_path(int slot, char *buf, size_t n)
{
#ifdef __vita__
    snprintf(buf, n, "ux0:data/ptvita/slot%d.sav", slot);
#else
    snprintf(buf, n, "ptvita_slot%d.sav", slot);
#endif
}

int sim_slot_exists(int slot)
{
    char path[64];
    FILE *f;
    if (slot < 0 || slot > 3)
        return 0;
    slot_path(slot, path, sizeof(path));
    f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return 1;
    }
    return 0;
}

int sim_slot_delete(int slot)
{
    char path[64];
    if (slot < 0 || slot > 3)
        return 0;
    slot_path(slot, path, sizeof(path));
    return remove(path) == 0;
}

int sim_save_slot(int slot)
{
    char path[64];
    FILE *f;
    uint32_t dims[2];
    if (slot < 0 || slot > 3)
        return 0;
    sim_ensure_data_dir();
    slot_path(slot, path, sizeof(path));
    f = fopen(path, "wb");
    if (!f)
        return 0;
    dims[0] = (uint32_t)SIM_WIDTH;
    dims[1] = (uint32_t)SIM_HEIGHT;
    fwrite(SAVE_MAGIC, 1, 8, f);
    fwrite(dims, sizeof(dims[0]), 2, f);
    fwrite(cells, sizeof(cells), 1, f);
    fwrite(temp_grid, sizeof(temp_grid), 1, f);
    fwrite(pv_grid, sizeof(pv_grid), 1, f);
    fclose(f);
    return 1;
}

int sim_load_slot(int slot)
{
    char path[64];
    char magic[9];
    uint32_t dims[2];
    FILE *f;
    if (slot < 0 || slot > 3)
        return 0;
    slot_path(slot, path, sizeof(path));
    f = fopen(path, "rb");
    if (!f)
        return 0;
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, SAVE_MAGIC, 8) != 0 ||
        fread(dims, sizeof(dims[0]), 2, f) != 2 ||
        dims[0] != (uint32_t)SIM_WIDTH || dims[1] != (uint32_t)SIM_HEIGHT) {
        fclose(f);
        return 0;
    }
    sim_init();
    if (fread(cells, sizeof(cells), 1, f) != 1 ||
        fread(temp_grid, sizeof(temp_grid), 1, f) != 1 ||
        fread(pv_grid, sizeof(pv_grid), 1, f) != 1) {
        fclose(f);
        return 0;
    }
    fclose(f);
    pv_rebuild_rows();
    gol_recount();
    memset(tile_dirty, 1, sizeof(tile_dirty));
    change_counter++; /* рендер перечитает сетку */
    return 1;
}

/* Тайл клетки и соседние - активны в следующем кадре; счётчик - для рендера. */
static void mark_active(int x, int y)
{
    int tx, ty, ax, ay;
    if ((unsigned int)x >= (unsigned int)SIM_WIDTH ||
        (unsigned int)y >= (unsigned int)SIM_HEIGHT)
        return;
    change_counter++; /* без атомиков: потерянный инкремент только дублирует значение */
    tx = x >> TILE_SHIFT;
    ty = y >> TILE_SHIFT;
    { /* кламп диапазонов один раз вместо проверок на каждой итерации */
      int ay0 = ty > 0 ? ty - 1 : 0, ay1 = ty + 1 < TILE_ROWS ? ty + 1 : TILE_ROWS - 1;
      int ax0 = tx > 0 ? tx - 1 : 0, ax1 = tx + 1 < TILE_COLS ? tx + 1 : TILE_COLS - 1;
      for (ay = ay0; ay <= ay1; ay++) {
          for (ax = ax0; ax <= ax1; ax++)
              tile_next[ay][ax] = 1;
          tile_dirty[ay] = 1;
      }
    }
}

/* --- Снимки для отмены сбора (L1+X на Вите) --- */
#define UNDO_DEPTH 4
/* Буферы снимков - статика BSS, не malloc: выделение ~25 МБ на Вите могло
 * отказать, и снимок тихо не делался (undo не работал). */
static sim_cell_t undo_cells[UNDO_DEPTH][SIM_HEIGHT][SIM_WIDTH];
static int16_t undo_temp[UNDO_DEPTH][SIM_HEIGHT][SIM_WIDTH];
static int16_t undo_pv[UNDO_DEPTH][PV_H][PV_W];
static int undo_next = 0, undo_count = 0;

int sim_undo_count(void) { return undo_count; }

void sim_snapshot(void)
{
    int s = undo_next;
    memcpy(undo_cells[s], cells, sizeof(cells));
    memcpy(undo_temp[s], temp_grid, sizeof(temp_grid));
    memcpy(undo_pv[s], pv_grid, sizeof(pv_grid));
    undo_next = (undo_next + 1) % UNDO_DEPTH;
    if (undo_count < UNDO_DEPTH)
        undo_count++;
}

void sim_undo(void)
{
    int s;
    if (!undo_count)
        return;
    undo_next = (undo_next + UNDO_DEPTH - 1) % UNDO_DEPTH;
    s = undo_next;
    undo_count--;
    memcpy(cells, undo_cells[s], sizeof(cells));
    memcpy(temp_grid, undo_temp[s], sizeof(temp_grid));
    memcpy(pv_grid, undo_pv[s], sizeof(pv_grid));
    pv_rebuild_rows();
    gol_recount();
    memset(tile_next, 1, sizeof(tile_next)); /* разбудить всё на след. кадре */
    memset(tile_dirty, 1, sizeof(tile_dirty));
    change_counter++;
}

int sim_debug_temp(int x, int y)
{
    if ((unsigned int)x >= (unsigned int)SIM_WIDTH || (unsigned int)y >= (unsigned int)SIM_HEIGHT)
        return 220;
    return temp_grid[y][x];
}

static void mark_active(int x, int y); /* fwd */
void sim_debug_set_temp(int x, int y, int t)
{
    if ((unsigned int)x >= (unsigned int)SIM_WIDTH || (unsigned int)y >= (unsigned int)SIM_HEIGHT)
        return;
    if (t > 30000) t = 30000;
    if (t < -2730) t = -2730;
    temp_grid[y][x] = (int16_t)t;
    mark_active(x, y); /* форсинг температуры = активность (тест-хук) */
}

void sim_debug_set_pv(int x, int y, int pv)
{
    if ((unsigned int)x >= (unsigned int)SIM_WIDTH || (unsigned int)y >= (unsigned int)SIM_HEIGHT)
        return;
    if (pv > 3000) pv = 3000;
    if (pv < -3000) pv = -3000;
    pv_grid[y >> 2][x >> 2] = (int16_t)pv;
    pv_mark(y);
    mark_active(x, y); /* форсинг давления = активность (тест-хук) */
}

int sim_debug_pv(int x, int y)
{
    return pv_at(x, y);
}

const int16_t *sim_temp_data(void) { return &temp_grid[0][0]; }
const uint8_t *sim_tile_dirty(void) { return tile_dirty; }
void sim_clear_tile_dirty(void) { memset(tile_dirty, 0, sizeof(tile_dirty)); }


const sim_cell_t *sim_grid(void) { return &cells[0][0]; }
sim_cell_t       *sim_grid_mut(void) { return &cells[0][0]; }

/* Монетка направления по позиции и кадру: без общего RNG-состояния и вызовов. */
static int dir_coin(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
                 (uint32_t)frame_id * 974634721u;
    h ^= h >> 13;
    h *= 1274126177u;
    return (h >> 16) & 1u ? 1 : -1;
}

/* Собственный LCG вместо rand(): детерминирован и одинаков на хосте и Vita. */
static uint32_t rng_next(void)
{
    /* Обычный LCG без атомиков: состояние общее у двух потоков, но запись
     * слова на ARM атомарна - худшее, что бывает, дубль случайного числа.
     * CAS на каждый вызов при 400к частиц/кадр стоил дороже самой симуляции. */
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 16;
}

static int rng_chance(int num, int den)
{
    return den <= 1 || (int)(rng_next() % (uint32_t)den) < num;
}

static int in_bounds(int x, int y)
{
    return x >= 0 && x < SIM_WIDTH && y >= 0 && y < SIM_HEIGHT;
}

static int is_powder_type_raw(mat_id_t t)
{
    switch (t) {
    case PT_SAND: case PT_SNOW: case PT_SALT: case PT_DUST: case PT_STNE:
    case PT_URAN: case PT_PLUT: case PT_GUNP: case PT_CLST: case PT_FWRK:
    case PT_BOMB: case PT_FIRW: /* сыпучие (аудит всех материалов v18) */
        return 1;
    default:
        return 0;
    }
}

static int is_liquid_type_raw(mat_id_t t)
{
    return t == PT_WATR || t == PT_OIL || t == PT_LAVA || t == PT_ACID;
}

static int is_explosive_type_raw(mat_id_t t)
{
    return t == PT_GUNP || t == PT_NITR || t == PT_CLST || t == PT_FWRK || t == PT_BANG ||
           t == PT_PLEX || t == PT_C5 || t == PT_FIRW || t == PT_BOMB ||
           t == PT_RBDM || t == PT_LRBD;
}

static int is_conductor_type_raw(mat_id_t t)
{
    /* PROP_CONDUCTS в эталоне, только твёрдые из списка, + PT_WIRE упрощённо
     * (в эталоне у WIRE свои WireWorld-правила, искра там идёт иначе). */
    switch (t) {
    /* v34-аудит по upstream PROP_CONDUCTS: сенсоры (LSNS/TSNS/VSNS/DTEC/PSNS/LDTC)
     * и THDR - НЕ проводники; MERC/NBLE/RSST - проводники. ARAY/BASE/BTRY/ELEC/
     * GENR/LAMP/LIGH/VIBR/WIRE оставлены как наше упрощение (upstream у них
     * особые правила логики, у нас единая модель искры). WATR/SLTW проводят
     * в эталоне, но у нас сознательно не проводят (искра в воде). */
    case PT_METL: case PT_IRON: case PT_GOLD: case PT_TTAN: case PT_WIRE:
    case PT_ARAY: case PT_BASE: case PT_BMTL: case PT_BREC: case PT_BRMT:
    case PT_BTRY: case PT_CBNW: case PT_GENR: case PT_LAMP: case PT_ELEC: case PT_ETRD:
    case PT_INWR: case PT_LIGH: case PT_LRBD: case PT_MERC:
    case PT_NBLE: case PT_NSCN: case PT_NTCT: case PT_PSCN: case PT_PTCT:
    case PT_PTNM: case PT_RBDM: case PT_RSST: case PT_SLCN: case PT_TESC:
    case PT_TUNG: case PT_VIBR:
        return 1;
    default:
        return 0;
    }
}

static void build_mat_flags(void)
{
    int i;
    if (mat_flags_ready)
        return;
    for (i = 0; i < PT_MAT_COUNT; i++) {
        uint8_t f = 0;
        if (mat_table[i].category == CAT_WALLS)
            f |= MF_WALL;
        if (is_powder_type_raw((mat_id_t)i))
            f |= MF_POWDER;
        if (is_liquid_type_raw((mat_id_t)i))
            f |= MF_LIQUID;
        if (is_explosive_type_raw((mat_id_t)i))
            f |= MF_EXPLOSIVE;
        if (is_conductor_type_raw((mat_id_t)i))
            f |= MF_CONDUCTOR;
        if (i == PT_URAN || i == PT_PLUT || i == PT_FIRE || i == PT_SPRK ||
            i == PT_SMKE || i == PT_NEUT || i == PT_LAVA || i == PT_PSTN ||
            i == PT_BOMB || i == PT_THDR || i == PT_WL_FAN || i == PT_IRON ||
            i == PT_PLNT || i == PT_VINE || i == PT_YEST || i == PT_VIBR ||
            i == PT_BVBR || i == PT_SPNG || i == PT_WIFI || i == PT_BOYL ||
            i == PT_GEL || i == PT_SING || i == PT_WHOL || i == PT_NWHL ||
            i == PT_BHOL || i == PT_NBHL || i == PT_PCLN || i == PT_PVOD ||
            i == PT_CLNE || i == PT_CONV || i == PT_WARP || i == PT_SOAP || i == PT_FOG ||
            i == PT_SEED || i == PT_EMP || i == PT_GENR || i == PT_LAMP ||
            i == PT_ANDG || i == PT_ORG || i == PT_NOTG || i == PT_XORG ||
            (i >= PT_GOL_GOL && i <= PT_GOL_BRAN))
            f |= MF_KEEP; /* лава не спит: иначе тайл засыпал после неудачного кадра и лава замирала */
        f |= MF_SWITCH; /* по умолчанию - быстрый путь в большой switch */
        if (f & MF_WALL)
            f &= (uint8_t)~MF_SWITCH;
        switch (i) { /* типы с early-if обработчиками в process_tiles - мимо быстрого пути */
        case PT_NONE: case PT_WL_FAN: case PT_BOMB: case PT_PLNT: case PT_SEED:
        case PT_VINE: case PT_YEST: case PT_SING: case PT_WHOL: case PT_BHOL:
        case PT_NWHL: case PT_NBHL: case PT_VIBR: case PT_BVBR: case PT_PCLN:
        case PT_PVOD: case PT_CONV: case PT_CLNE: case PT_SPNG: case PT_WARP:
        case PT_WIFI: case PT_BOYL: case PT_GEL: case PT_SOAP: case PT_FOG:
        case PT_EMP: case PT_PTCT: case PT_NTCT: case PT_PSNS: case PT_TSNS:
        case PT_LSNS: case PT_LDTC: case PT_VSNS: case PT_ETRD: case PT_DTEC:
        case PT_BTRY: case PT_GENR: case PT_LAMP: case PT_ANDG: case PT_ORG:
        case PT_NOTG: case PT_XORG: case PT_PLSM: case PT_EXOT: case PT_PRTO:
        case PT_BCOL:
            f &= (uint8_t)~MF_SWITCH;
            break;
        default:
            break;
        }
        mat_flags[i] = f;
    }
    mat_flags_ready = 1;
}

/* Быстрые проверки по таблице флагов (238 байт - влезает в кэш L1). */
static int is_wall(mat_id_t type)
{
    return (unsigned int)type < (unsigned int)PT_MAT_COUNT &&
           (mat_flags[(unsigned int)type] & MF_WALL) != 0;
}

static int is_powder_type(mat_id_t t)
{
    return (unsigned int)t < (unsigned int)PT_MAT_COUNT &&
           (mat_flags[(unsigned int)t] & MF_POWDER) != 0;
}

static int is_liquid_type(mat_id_t t)
{
    return (unsigned int)t < (unsigned int)PT_MAT_COUNT &&
           (mat_flags[(unsigned int)t] & MF_LIQUID) != 0;
}

static int is_explosive_type(mat_id_t t)
{
    return (unsigned int)t < (unsigned int)PT_MAT_COUNT &&
           (mat_flags[(unsigned int)t] & MF_EXPLOSIVE) != 0;
}

static int is_conductor_type(mat_id_t t)
{
    return (unsigned int)t < (unsigned int)PT_MAT_COUNT &&
           (mat_flags[(unsigned int)t] & MF_CONDUCTOR) != 0;
}

/* Горючесть по таблице эталона (Flammable>0): шанс возгорания у тепла. */
static int is_flammable_generic(mat_id_t t)
{
    return (unsigned int)t < (unsigned int)PT_MAT_COUNT && mat_flammable[t] > 0;
}

static void set_cell(int x, int y, mat_id_t type)
{
    sim_cell_t *cell = &cells[y][x];
    { mat_id_t oldt = (mat_id_t)cell->type;
      gol_count += (is_gol_type(type) ? 1 : 0) - (is_gol_type(oldt) ? 1 : 0);
      if (is_gol_type(type))
          gol_mark_tile(x, y); }
    cell->type = (uint16_t)type;
    cell->vx = 0;
    cell->vy = 0;
    cell->ctype = PT_NONE;
    cell->life = 0;
    if (type == PT_FIRE) {
        cell->life = (int16_t)(FIRE_LIFE_BASE + (int)(rng_next() % FIRE_LIFE_VAR));
    } else if (type == PT_SPRK) {
        cell->life = SPRK_LIFE;
    } else if (type == PT_SMKE) {
        cell->life = SMKE_LIFE;
    } else if (type == PT_DEUT) {
        cell->life = 10; /* концентрация по умолчанию (эталон: DefaultProperties.life = 10) */
    } else if (type == PT_NEUT) {
        cell->vx = (int8_t)((int)(rng_next() % 3u) - 1);
        cell->vy = (int8_t)((int)(rng_next() % 3u) - 1);
        if (cell->vx == 0 && cell->vy == 0)
            cell->vx = 1;
        if (cell->vy == 0)
            cell->vy = (int8_t)((rng_next() & 1u) ? 1 : -1); /* vy=0: нейтрон навсегда мимо цели */
        cell->life = (int16_t)(NEUT_LIFE - 80 + (int)(rng_next() % 181u)); /* жизнь +-80: нейтроны не умирают разом */
    } else if (type == PT_ACID || type == PT_CAUS) {
        cell->life = 75; /* эталон: DefaultProperties.life = 75 */
    } else if (type == PT_BASE) {
        cell->life = 76; /* эталон: DefaultProperties.life = 76 */
    } else if (type == PT_PROT) {
        cell->life = 680; /* эталон: PROT создаётся с жизнью 680 */
    } else if (type == PT_SING) {
        cell->life = (int16_t)(60 + (int)(rng_next() % 50u)); /* эталон create: life 60..109 */
    } else if (type == PT_GLAS) {
        cell->ctype = (uint16_t)(int16_t)(pv_at(x, y) * 64 / 10); /* эталон create: tmp3 = press */
    } else if (type == PT_PLSM) {
        cell->life = (int16_t)(50 + (int)(rng_next() % 150u)); /* эталон create: life 50..199 */
    } else if (type == PT_THDR) {
        /* молния: падает вниз (эталон Gravity=0.6), боковое вихляние случайно */
        cell->vx = (int8_t)((int)(rng_next() % 3u) - 1);
        cell->vy = 1;
        cell->life = 500; /* долетает через весь экран */
    } else if (type == PT_FUSE) {
        cell->life = 50;   /* эталон: DefaultProperties.life = 50 */
        cell->ctype = 50;  /* эталон: DefaultProperties.tmp = 50 (в ctype) */
    } else if (type == PT_EMBR) {
        cell->life = 50;   /* эталон: EMBR жизнь 50 */
    } else if (type == PT_LSNS || type == PT_TSNS || type == PT_VSNS || type == PT_DTEC) {
        cell->vx = 2;      /* эталон: tmp2 (радиус сенсора) по умолчанию 2; у нас в vx */
    }
    cell->update_frame = 0;
    temp_grid[y][x] = (unsigned int)type < (unsigned int)PT_MAT_COUNT
                      ? mat_default_temp[type] : 220; /* эталон: DefaultProperties.temp */
    mark_active(x, y);
}

static void engines_reset(void); /* двигатели с коленвалом v27, ниже */

void sim_init(void)
{
    build_mat_flags();
    engines_reset();
    rng_state = 0x12345678u;
    frame_id = 0;
    memset(cells, 0, sizeof(cells)); /* PT_NONE == 0 */
    memset(tile_active, 0, sizeof(tile_active));
    memset(tile_next, 1, sizeof(tile_next));
    memset(tile_dirty, 1, sizeof(tile_dirty));
    memset(tile_thermal, 0, sizeof(tile_thermal));
    memset(tile_thermal_next, 0, sizeof(tile_thermal_next)); /* первый кадр - все тайлы активны */
    memset(pv_row_cur, 0, sizeof(pv_row_cur));
    memset(pv_row_next, 0, sizeof(pv_row_next));
    memset(pv_grid, 0, sizeof(pv_grid));
    gol_count = 0;
    memset(gol_tile_cur, 0, sizeof(gol_tile_cur));
    memset(gol_tile_next, 0, sizeof(gol_tile_next));
    memset(gol_out, 0, sizeof(gol_out));
    memset(gol_cand, 0, sizeof(gol_cand));
    { int16_t *tf = &temp_grid[0][0]; int i; for (i = 0; i < SIM_WIDTH * SIM_HEIGHT; i++) tf[i] = 220; }
    change_counter++; /* рендер не пропустит первый кадр */
}

void sim_clear(void)
{
    engines_reset(); /* сцену стёрли - двигатели забыты */
    memset(cells, 0, sizeof(cells));
    memset(pv_grid, 0, sizeof(pv_grid));
    memset(pv_row_cur, 0, sizeof(pv_row_cur));
    memset(pv_row_next, 0, sizeof(pv_row_next));
    gol_count = 0;
    memset(gol_tile_cur, 0, sizeof(gol_tile_cur));
    memset(gol_tile_next, 0, sizeof(gol_tile_next));
    memset(gol_out, 0, sizeof(gol_out));
    memset(gol_cand, 0, sizeof(gol_cand));
    { int16_t *tf = &temp_grid[0][0]; int i; for (i = 0; i < SIM_WIDTH * SIM_HEIGHT; i++) tf[i] = 220; }
    memset(tile_next, 1, sizeof(tile_next));
    memset(tile_dirty, 1, sizeof(tile_dirty));
    memset(tile_thermal, 0, sizeof(tile_thermal));
    memset(tile_thermal_next, 0, sizeof(tile_thermal_next));
    change_counter++;
}

/* Быстрые кисти: штамп-диск по строковым span'ам (полуширина строки диска -
 * предрасчёт на радиус), линия - корректный Брезенхем всех октантов.
 * paint_put не зовёт set_cell на занятые клетки и на ластик по пустому:
 * перекрытия штампов линии раньше платили полную цену set_cell на клетку. */
static int8_t circ_span[65][129];
static uint8_t circ_span_ready[65];
static void circ_build(int r)
{
    int dy;
    if (circ_span_ready[r])
        return;
    for (dy = -r; dy <= r; dy++) {
        int w = 0;
        while (w <= r && w * w + dy * dy <= r * r)
            w++;
        circ_span[r][dy + r] = (int8_t)(w - 1);
    }
    circ_span_ready[r] = 1;
}
static inline void paint_put(int x, int y, mat_id_t mat)
{
    sim_cell_t *c = &cells[y][x];
    if (mat != PT_NONE) {
        if ((mat_id_t)c->type != PT_NONE)
            return; /* занято - не заменяем (старое поведение кистей) */
    } else if ((mat_id_t)c->type == PT_NONE) {
        return; /* ластик по пустому месту - делать нечего */
    }
    set_cell(x, y, mat);
}
static void paint_disc(int cx, int cy, int radius, mat_id_t mat)
{
    int y0 = cy - radius, y1 = cy + radius, y;
    if (y0 < 0) y0 = 0;
    if (y1 >= SIM_HEIGHT) y1 = SIM_HEIGHT - 1;
    for (y = y0; y <= y1; y++) {
        int w = circ_span[radius][y - cy + radius];
        int x0 = cx - w, x1 = cx + w, x;
        if (x0 < 0) x0 = 0;
        if (x1 >= SIM_WIDTH) x1 = SIM_WIDTH - 1;
        for (x = x0; x <= x1; x++)
            paint_put(x, y, mat);
    }
}
static int paint_clamp_r(int radius)
{
    if (radius < 0)
        radius = 0;
    if (radius > 64)
        radius = 64;
    circ_build(radius);
    return radius;
}

void sim_paint_circle(int cx, int cy, int radius, mat_id_t mat)
{
    if (mat >= PT_MAT_COUNT)
        return;
    paint_disc(cx, cy, paint_clamp_r(radius), mat);
}

/* Квадратная кисть (2r+1)x(2r+1): ровные стены и блоки. */
void sim_paint_square(int cx, int cy, int radius, mat_id_t mat)
{
    int x0, x1, y0, y1, x, y;
    if (mat >= PT_MAT_COUNT)
        return;
    radius = paint_clamp_r(radius);
    x0 = cx - radius; x1 = cx + radius;
    y0 = cy - radius; y1 = cy + radius;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SIM_WIDTH) x1 = SIM_WIDTH - 1;
    if (y1 >= SIM_HEIGHT) y1 = SIM_HEIGHT - 1;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            paint_put(x, y, mat);
}

/* Линия-кисть: Брезенхем между предыдущей и текущей точками касания,
 * штамп-диск радиуса r в каждой точке пути. */
void sim_paint_line(int x0, int y0, int x1, int y1, int radius, mat_id_t mat)
{
    int dx, dy, sx, sy, err, x, y, guard, max_steps;
    if (mat >= PT_MAT_COUNT)
        return;
    radius = paint_clamp_r(radius);
    dx = x1 > x0 ? x1 - x0 : x0 - x1;
    dy = y1 > y0 ? y1 - y0 : y0 - y1;
    sx = x0 < x1 ? 1 : -1;
    sy = y0 < y1 ? 1 : -1;
    err = dx - dy;
    x = x0; y = y0;
    max_steps = (dx > dy ? dx : dy) + 2;
    for (guard = 0; guard <= max_steps; guard++) {
        int e2;
        paint_disc(x, y, radius, mat);
        if (x == x1 && y == y1)
            break;
        e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 < dx) { err += dx; y += sy; }
    }
}

/* --- Пресеты-сцены v26 (sim_preset) --- */
static void preset_rect(int x0, int y0, int x1, int y1, mat_id_t t)
{
    int x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            if (in_bounds(x, y))
                set_cell(x, y, t);
}

static void preset_temp_rect(int x0, int y0, int x1, int y1, int tp)
{
    int x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            if (in_bounds(x, y))
                temp_grid[y][x] = (int16_t)(tp > 30000 ? 30000 : tp);
}

static void preset_ground(void)
{
    preset_rect(20, 430, 939, 437, PT_WL_WALL); /* земля на всю ширину */
}

static void preset_house(void)
{
    /* Домик: деревянные стены, кирпичная крыша, камин с огнём и дымоход. */
    preset_ground();
    preset_rect(360, 426, 600, 429, PT_WOOD);   /* пол */
    preset_rect(360, 348, 363, 425, PT_WOOD);   /* левая стена */
    preset_rect(596, 348, 599, 425, PT_WOOD);   /* правая стена */
    preset_rect(360, 362, 363, 378, PT_GLAS);   /* окна - стекло */
    preset_rect(596, 362, 599, 378, PT_GLAS);
    preset_rect(596, 402, 599, 425, PT_NONE);   /* дверной проём */
    preset_rect(600, 400, 603, 425, PT_WOOD);   /* дверь */
    /* крыша ступенями */
    preset_rect(348, 340, 612, 343, PT_WL_WALL);
    preset_rect(364, 332, 596, 335, PT_WL_WALL);
    preset_rect(380, 324, 580, 327, PT_WL_WALL);
    preset_rect(396, 316, 564, 319, PT_WL_WALL);
    preset_rect(412, 308, 548, 311, PT_WL_WALL);
    preset_rect(428, 300, 532, 303, PT_WOOD);   /* конёк */
    /* камин: кирпичные столбы, топка, дымоход сквозь крышу */
    preset_rect(364, 352, 371, 425, PT_WL_WALL);
    preset_rect(412, 352, 423, 425, PT_WL_WALL);
    preset_rect(364, 380, 423, 387, PT_WL_WALL);   /* перемычка/полка */
    preset_rect(372, 258, 383, 379, PT_WL_WALL);   /* дымоход слева */
    preset_rect(400, 258, 411, 379, PT_WL_WALL);   /* дымоход справа */
    preset_rect(368, 254, 383, 257, PT_WL_WALL);   /* оголовок */
    preset_rect(400, 254, 415, 257, PT_WL_WALL);
    preset_rect(372, 388, 411, 425, PT_NONE);   /* топка */
    preset_rect(384, 258, 399, 379, PT_NONE);   /* канал дымохода */
    preset_rect(368, 424, 427, 425, PT_WL_WALL);   /* подставка камина */
    /* огонь, поленья и угольное ложе в топке (уголь тлеет долго) */
    preset_rect(378, 421, 405, 423, PT_COAL);
    preset_rect(380, 416, 403, 420, PT_WOOD);
    preset_rect(384, 410, 399, 415, PT_FIRE);
    /* мебель: стол, кровать, полки с книгами, ковёр */
    preset_rect(470, 406, 525, 408, PT_WOOD);
    preset_rect(474, 409, 477, 425, PT_WOOD);
    preset_rect(517, 409, 520, 425, PT_WOOD);
    preset_rect(545, 418, 592, 425, PT_WOOD);   /* кровать: каркас */
    preset_rect(548, 410, 589, 417, PT_WAX);    /* матрас */
    preset_rect(550, 404, 565, 409, PT_SNOW);   /* подушка */
    preset_rect(440, 360, 443, 425, PT_WOOD);   /* книжный шкаф */
    preset_rect(462, 360, 465, 425, PT_WOOD);
    preset_rect(440, 380, 465, 382, PT_WOOD);
    preset_rect(440, 402, 465, 404, PT_WOOD);
    preset_rect(446, 371, 450, 379, PT_GOLD);
    preset_rect(452, 371, 456, 379, PT_BIZRS);
    preset_rect(458, 371, 460, 379, PT_QRTZ);
    preset_rect(446, 393, 450, 401, PT_COAL);
    preset_rect(452, 393, 456, 401, PT_BIZRS);
    preset_rect(446, 413, 460, 421, PT_QRTZ);
    preset_rect(470, 424, 540, 425, PT_WAX);    /* ковёр на полу */
    /* снаружи: дерево с зелёной кроной, забор, дорожка */
    preset_rect(650, 370, 659, 429, PT_WOOD);
    preset_rect(620, 300, 690, 329, PT_BIZRS);
    preset_rect(605, 330, 705, 359, PT_BIZRS);
    preset_rect(285, 405, 289, 429, PT_WOOD);
    preset_rect(315, 405, 319, 429, PT_WOOD);
    preset_rect(285, 412, 349, 414, PT_WOOD);
    preset_rect(285, 420, 349, 422, PT_WOOD);
    preset_rect(604, 428, 660, 429, PT_SAND);
}

static void preset_flat(void)
{
    /* Квартира-студия из дерева и воска: всё горючее, можно сжечь.
     * Огонь при загрузке НЕ ставится - квартира целая, поджигай сам. */
    preset_ground();
    preset_rect(180, 426, 850, 431, PT_WL_WALL); /* плита перекрытия */
    preset_rect(188, 424, 771, 425, PT_WOOD); /* деревянный пол на всю квартиру: огонь идёт по нему от мебели к мебели */
    preset_rect(180, 295, 187, 425, PT_WL_WALL); /* левая стена дома */
    preset_rect(772, 295, 779, 425, PT_WL_WALL); /* правая стена */
    preset_rect(180, 362, 187, 384, PT_GLAS);    /* окна */
    preset_rect(772, 362, 779, 384, PT_GLAS);
    preset_rect(180, 294, 779, 301, PT_WL_WALL); /* крыша */
    preset_rect(180, 286, 779, 289, PT_BRCK);    /* карниз */
    preset_rect(772, 392, 779, 425, PT_NONE);    /* дверь на балкон */
    preset_rect(780, 424, 852, 429, PT_WL_WALL); /* балконная плита */
    preset_rect(846, 395, 851, 423, PT_WOOD);    /* ограждение балкона */
    preset_rect(846, 395, 851, 397, PT_WOOD);
    /* кухня слева: тумба, плита, бутыль масла, подвесной шкаф */
    preset_rect(188, 400, 262, 425, PT_WOOD);
    preset_rect(188, 396, 266, 399, PT_METL);
    preset_rect(198, 390, 213, 395, PT_COAL);
    preset_rect(228, 390, 243, 395, PT_COAL);
    preset_rect(195, 335, 258, 338, PT_WOOD);
    preset_rect(200, 339, 253, 362, PT_WOOD);
    preset_rect(215, 378, 232, 395, PT_GLAS);    /* бутыль */
    preset_rect(218, 383, 229, 392, PT_OIL);     /* масло внутри стекла */
    /* холодильник */
    preset_rect(272, 345, 304, 425, PT_METL);
    preset_rect(296, 362, 299, 382, PT_GOLD);
    /* дрова в корзине у кухни */
    preset_rect(312, 410, 330, 425, PT_BRCK);
    preset_rect(315, 404, 327, 409, PT_WOOD);
    /* обеденный стол и стулья */
    preset_rect(340, 405, 405, 407, PT_WOOD);
    preset_rect(345, 408, 348, 425, PT_WOOD);
    preset_rect(392, 408, 395, 425, PT_WOOD);
    preset_rect(322, 390, 336, 425, PT_WOOD);
    preset_rect(410, 390, 424, 425, PT_WOOD);
    /* диван с подушками и ковёр */
    preset_rect(445, 414, 545, 425, PT_WOOD);
    preset_rect(448, 402, 542, 413, PT_WAX);
    preset_rect(445, 372, 457, 413, PT_WAX);
    preset_rect(450, 422, 560, 423, PT_WAX);    /* ковёр поверх пола */
    /* телевизор на тумбе (смотрит на диван) */
    preset_rect(575, 415, 645, 425, PT_WOOD);
    preset_rect(580, 365, 642, 400, PT_METL);
    preset_rect(587, 372, 612, 393, PT_GLAS);
    /* растение между ТВ и кроватью */
    preset_rect(652, 410, 668, 425, PT_BRCK);
    preset_rect(648, 375, 672, 395, PT_BIZRS);
    preset_rect(643, 395, 677, 409, PT_BIZRS);
    /* кровать справа */
    preset_rect(686, 418, 768, 425, PT_WOOD);
    preset_rect(689, 410, 765, 417, PT_WAX);
    preset_rect(756, 380, 768, 425, PT_WOOD);
    preset_rect(691, 404, 708, 409, PT_SNOW);
    /* перегородка-экран между кухней и комнатой (сверху) */
    preset_rect(428, 302, 433, 358, PT_WOOD);
}

static void preset_npp(void)
{
    /* Мини АЭС: толстый контур, бассейн с водой, ядро URAN/PLUT,
     * управляющие стержни, вентиляция паром, генератор и ЛЭП к домику. */
    preset_ground();
    /* контур реактора */
    preset_rect(150, 424, 450, 429, PT_WL_WALL); /* фундамент */
    preset_rect(150, 235, 159, 423, PT_WL_WALL);
    preset_rect(440, 235, 449, 423, PT_WL_WALL);
    preset_rect(150, 235, 449, 244, PT_WL_WALL); /* крыша контура */
    preset_rect(160, 245, 163, 423, PT_METL);    /* внутренняя облицовка */
    preset_rect(436, 245, 439, 423, PT_METL);
    /* венттруба над крышей */
    preset_rect(330, 170, 335, 234, PT_METL);
    preset_rect(361, 170, 366, 234, PT_METL);
    preset_rect(330, 165, 343, 169, PT_METL);
    preset_rect(353, 165, 366, 169, PT_METL);
    preset_rect(335, 235, 360, 244, PT_NONE);    /* отверстие в крыше */
    /* ферма-мостик и стержни управления */
    preset_rect(175, 260, 424, 263, PT_METL);
    preset_rect(242, 264, 244, 385, PT_METL);
    preset_rect(272, 264, 274, 385, PT_METL);
    preset_rect(302, 264, 304, 385, PT_METL);
    preset_rect(332, 264, 334, 385, PT_METL);
    preset_rect(238, 245, 248, 259, PT_BMTL);    /* приводы стержней */
    preset_rect(268, 245, 278, 259, PT_BMTL);
    preset_rect(298, 245, 308, 259, PT_BMTL);
    preset_rect(328, 245, 338, 259, PT_BMTL);
    /* бассейн и ядро */
    preset_rect(175, 340, 424, 407, PT_WATR);
    preset_rect(255, 408, 345, 423, PT_URAN);
    preset_rect(255, 408, 345, 411, PT_LAVA); /* раскалённый верх ядра: греет бассейн, пар идёт в трубу (PLUT-ядро съедало уран каскадом) */
    preset_rect(300, 350, 300, 350, PT_NEUT); /* один нейтрон в бассейне для оживления */
    /* ядро горячее: нижняя вода почти кипит, пар пойдёт в трубу */
    preset_temp_rect(255, 408, 345, 423, 2600);
    preset_temp_rect(175, 390, 424, 407, 900);
    /* табличка с предупреждением на внешней стене */
    preset_rect(450, 278, 457, 312, PT_GOLD);
    preset_rect(452, 288, 455, 302, PT_BCOL);
    /* машинный зал с генератором (BTRY искрит на проводник) */
    preset_rect(560, 350, 563, 425, PT_BRCK);
    preset_rect(736, 350, 739, 425, PT_BRCK);
    preset_rect(556, 342, 743, 349, PT_BRCK);
    preset_rect(552, 338, 747, 341, PT_METL);
    preset_rect(560, 424, 739, 425, PT_BRCK);
    preset_rect(590, 390, 640, 423, PT_BTRY);
    preset_rect(600, 386, 610, 389, PT_METL);
    preset_rect(620, 386, 630, 389, PT_METL);
    preset_rect(632, 361, 635, 389, PT_METL);    /* стойка к ЛЭП */
    /* ЛЭП на опорах к приёмнику справа */
    preset_rect(630, 360, 812, 360, PT_METL);
    preset_rect(680, 361, 683, 429, PT_BRCK);
    preset_rect(740, 361, 743, 429, PT_BRCK);
    preset_rect(795, 361, 798, 429, PT_BRCK);
    preset_rect(805, 395, 858, 398, PT_BRCK);    /* приёмник: основание */
    preset_rect(820, 365, 840, 394, PT_TESC);
    preset_rect(828, 361, 831, 394, PT_METL);
    preset_rect(815, 399, 845, 425, PT_BRCK);
}

static int engine_build_preset(int ox, int oy, int ux, int uy,
                               int crank_r, int rod_len, int wheel_r, float theta0,
                               int piston_h, int piston_w, int shaft_len,
                               int frame_len, int inlet_to_y);

static void preset_steam(void)
{
    /* Паровой двигатель v27: котёл на лавовой топке, пар в коллектор и
     * в цилиндры двух машин с коленвалами (большой и маленькой).
     * Поршень + шатун + коленвал с маховиком - настоящий цикл от пара. */
    const float th0 = 2.4416f; /* старт не в мёртвой точке */
    preset_ground();
    /* топка: лава под вольфрамовой плитой, неразрушаемые стенки */
    preset_rect(90, 388, 230, 393, PT_TUNG);
    preset_rect(80, 394, 89, 429, PT_WL_WALL);
    preset_rect(231, 394, 240, 429, PT_WL_WALL);
    preset_rect(80, 426, 240, 429, PT_WL_WALL);
    preset_rect(90, 394, 230, 425, PT_LAVA);
    /* котёл: высокий бак, воды много, паровое пространство у крыши */
    preset_rect(80, 200, 95, 387, PT_WL_WALL);
    preset_rect(225, 200, 240, 387, PT_WL_WALL);
    preset_rect(80, 200, 240, 207, PT_WL_WALL);
    preset_rect(96, 260, 224, 387, PT_WATR);
    preset_temp_rect(96, 378, 224, 387, 990);   /* нижний слой почти кипит */
    preset_temp_rect(90, 388, 230, 393, 6000);  /* плита раскалена */
    /* короткая подъёмная труба от котла к коллектору */
    preset_rect(195, 150, 200, 199, PT_METL);
    preset_rect(215, 150, 220, 199, PT_METL);
    /* коллектор пара над машинами */
    preset_rect(195, 128, 310, 133, PT_METL);
    preset_rect(195, 144, 310, 149, PT_METL);
    preset_rect(195, 128, 200, 149, PT_METL);
    preset_rect(305, 128, 310, 149, PT_METL);
    /* паропровод к малой машине: от правой стены котла вниз к её цилиндру */
    preset_rect(250, 150, 258, 213, PT_BRCK);   /* стойка коллектора */
    preset_rect(240, 214, 301, 219, PT_METL);
    preset_rect(240, 228, 301, 233, PT_METL);
    preset_rect(296, 228, 297, 348, PT_METL);   /* опуск (стенки) */
    preset_rect(302, 228, 303, 348, PT_METL);
    preset_rect(250, 234, 258, 429, PT_BRCK);   /* опора под трубой до земли */
    /* две паровые машины с коленвалами разного размера */
    engine_build_preset(560, 196, 1, 0, 22, 173, 48, th0, 13, 8, 65, 232, 150);
    engine_build_preset(470, 341, 1, 0, 12, 115, 26, th0, 7, 6, 34, 87, -1);
    preset_rect(561, 196, 561, 196, PT_GENR);      /* обмотка на валу большой машины */
    preset_rect(562, 196, 578, 196, PT_WIRE);      /* проводок от обмотки */
    preset_rect(579, 196, 579, 196, PT_LAMP);      /* лампочка на конце проводка */
    /* отверстия и соединения паропроводов */
    preset_rect(201, 200, 214, 207, PT_NONE);   /* крыша котла -> труба */
    preset_rect(225, 220, 240, 227, PT_NONE);   /* стена котла -> малая труба */
    preset_rect(201, 144, 214, 149, PT_NONE);   /* труба -> коллектор */
    preset_rect(288, 144, 291, 149, PT_NONE);   /* коллектор -> патрубок большой машины */
    preset_rect(298, 228, 301, 233, PT_NONE);   /* малая труба -> опуск */
    preset_rect(299, 334, 301, 338, PT_NONE);   /* опуск -> паровое отверстие малой машины */
    /* пар уже везде горячий: машины стартуют сразу и долго идут */
    preset_rect(96, 208, 224, 259, PT_WTRV);
    preset_temp_rect(96, 208, 224, 259, 5000);
    preset_rect(201, 150, 214, 199, PT_WTRV);
    preset_temp_rect(201, 150, 214, 199, 5000);
    preset_rect(201, 134, 304, 143, PT_WTRV);
    preset_temp_rect(201, 134, 304, 143, 5000);
    preset_rect(289, 150, 291, 185, PT_WTRV);
    preset_temp_rect(289, 150, 291, 185, 5000);
    preset_rect(241, 220, 303, 227, PT_WTRV);
    preset_temp_rect(241, 220, 303, 227, 5000);
    preset_rect(298, 228, 301, 338, PT_WTRV);
    preset_temp_rect(298, 228, 301, 338, 5000);
    preset_rect(293, 190, 298, 202, PT_WTRV);   /* за поршнем большой машины */
    preset_temp_rect(293, 190, 298, 202, 5000);
    preset_rect(304, 338, 306, 344, PT_WTRV);   /* за поршнем малой машины */
    preset_temp_rect(304, 338, 306, 344, 5000);
}

static void preset_4cyl(void); /* v37: определение после постройки двигателей */

static void preset_ice(void)
{
    /* Бензиновый ДВС v32: камера сгорания за поршнем (задняя крышка слева,
     * коленвал справа). Топливовоздушный заряд H2+O2 подаётся из бака
     * сверху через патрубок в задней крышке; свеча у внутренней грани
     * головки получает искру от BTRY по проводу; продукты сгорания уходят
     * обратно в патрубок и через прорезь штока. Генератор на валу. */
    const float th0 = 0.7f; /* старт не в мёртвой точке */
    int cx3;
    preset_ground();
    /* мотор на полке */
    preset_rect(228, 302, 470, 308, PT_BRCK);
    preset_rect(236, 309, 244, 429, PT_BRCK);
    preset_rect(448, 309, 456, 429, PT_BRCK);
    engine_build_preset(430, 250, 1, 0, 12, 110, 34, th0, 9, 7, 18, 40, 150);
    /* бак топлива: слева водород, справа кислород, перегородка посередине */
    preset_rect(224, 78, 336, 84, PT_WL_WALL);
    preset_rect(224, 138, 336, 144, PT_WL_WALL);
    preset_rect(279, 138, 281, 144, PT_NONE); /* v33: отверстие в дне бака над патрубком - иначе топливо не поступает */
    preset_rect(224, 78, 230, 144, PT_WL_WALL);
    preset_rect(330, 78, 336, 144, PT_WL_WALL);
    preset_rect(279, 85, 281, 137, PT_WL_WALL);
    preset_rect(231, 85, 278, 137, PT_H2);
    preset_rect(282, 85, 329, 137, PT_O2);
    /* ножки бака до полки */
    preset_rect(232, 145, 238, 301, PT_BRCK);
    preset_rect(324, 145, 330, 301, PT_BRCK);
    /* патрубок от бака к патрубку двигателя (x=280) */
    preset_rect(276, 145, 278, 164, PT_METL);
    preset_rect(282, 145, 284, 164, PT_METL);
    /* свеча: провод от батарейки к внутренней грани головки (x=283) */
    preset_rect(246, 244, 251, 256, PT_BTRY);
    preset_rect(252, 250, 283, 250, PT_METL);
    /* заряд в камере сгорания: чередующиеся столбики H2/O2 */
    for (cx3 = 284; cx3 <= 305; cx3++)
        preset_rect(cx3, 246, cx3, 254, (cx3 & 1) ? PT_H2 : PT_O2);
    /* генератор на валу + лампа, как у паровой машины */
    preset_rect(431, 250, 431, 250, PT_GENR);
    preset_rect(432, 250, 448, 250, PT_WIRE);
    preset_rect(449, 250, 449, 250, PT_LAMP);
}

static void preset_rifle(void)
{
    /* Винтовка v32: порох в патроннике, канал ствола, дульный тормоз.
     * Батарейка на ложе искрит в затвор - винтовка стреляет сама вскоре
     * после загрузки. Дальше: красть порох заново и поджигать искрой. */
    preset_ground();
    /* стол */
    preset_rect(120, 342, 472, 347, PT_WOOD);
    preset_rect(132, 348, 140, 429, PT_WL_WALL);
    preset_rect(446, 348, 454, 429, PT_WL_WALL);
    /* ложа и приклад */
    preset_rect(150, 330, 212, 341, PT_WOOD);
    preset_rect(150, 330, 160, 345, PT_WOOD);
    /* v33: ствольная коробка и спуск сидят в INSL-ложементе - искры и тепло
     * не достают до деревянной ложи, она не загорается от собственной автоматики */
    preset_rect(195, 326, 216, 341, PT_INSL);
    /* ствольная коробка: затвор слева, рейки сверху/снизу, патронник открыт в ствол */
    preset_rect(206, 327, 215, 332, PT_METL);
    preset_rect(216, 327, 233, 328, PT_METL);
    preset_rect(216, 331, 233, 332, PT_METL);
    preset_rect(216, 329, 223, 330, PT_GUNP);
    /* ствол: верх/низ металлические, канал y329..330 пуст до дула */
    preset_rect(233, 327, 400, 328, PT_METL);
    preset_rect(233, 331, 400, 332, PT_METL);
    preset_rect(398, 325, 400, 328, PT_METL); /* дульный тормоз */
    preset_rect(398, 331, 400, 334, PT_METL);
    /* спуск: батарейка и провод к затвору (внутри INSL-ложемента) */
    preset_rect(196, 334, 200, 337, PT_BTRY);
    preset_rect(201, 333, 213, 333, PT_METL);
    /* запас пороха на столе под стволом */
    preset_rect(300, 338, 307, 341, PT_GUNP);
    /* мишени: стекло, кирпич, доска */
    preset_rect(414, 320, 418, 341, PT_GLAS);
    preset_rect(422, 308, 431, 341, PT_BREC);
    preset_rect(435, 300, 438, 341, PT_WOOD);
}

/* v35: компьютер 2x2 - умножение двух 2-битных чисел искрой-кнопками.
 * Входы: GOLD-колонка = SET (установить бит), IRON-колонка = RESET (сбросить).
 * Нажатие = провести искру по колонке (или подвести искру к её концу).
 * Каждый бит - SR-защёлка (ORG+NOTG, перекрёстные связи по WI FI), дальше
 * комбинационная схема: частные произведения, XOR-сумматоры, carry.
 * Результат - лампы P3 P2 P1 P0. Каналы: биты по 6 (S,R,Q,Qbar,ORG1o,ORG2o),
 * ядро 25..32. Канал зашит в температуру WIFI-клетки: temp = 731+(ch-1)*1000. */
static void comp_wifi(int x, int y, int ch)
{
    set_cell(x, y, PT_WIFI);
    temp_grid[y][x] = (int16_t)(731 + (ch - 1) * 1000);
}

/* Приёмник WI FI-канала: NSCN-клетка; WIFI-канал с неё со стороны side */
static void comp_recv(int x, int y, int ch, int side)
{
    set_cell(x, y, PT_NSCN);
    comp_wifi(x + side, y, ch);
}

/* Приёмник кнопки (x,y - вход вентиля): канал зажигает NSCN-вход сразу
 * и сенсор PSCN; три DLAY (40/90/150 кадров, без провалов больше памяти
 * вентиля) повторяют импульс через эхо (x-2,y) -> провод (x-1,y-1) ->
 * вход. Длинный импульс обязателен: переключение защёлки занимает
 * ~150 кадров (память ORG + память NOT), и кнопка должна держать
 * вход всё это время, иначе оба NOT защёлки просыпаются одновременно
 * и она уходит в автоколебание.
 * Геометрия против самовозбуждения: вход - NSCN (его искру отправитель
 * канала не видит), провод эха идёт по диагонали мимо отправителя
 * входа (иначе искра провода перезапускала канал по кругу). */
static void comp_button_recv(int x, int y, int ch)
{
    set_cell(x, y, PT_NSCN);              /* вход вентиля (прямой импульс) */
    comp_wifi(x - 1, y + 1, ch);          /* отправитель канала для входа */
    set_cell(x - 4, y, PT_PSCN);          /* сенсор DLAY */
    comp_wifi(x - 5, y, ch);              /* отправитель канала для сенсора */
    set_cell(x - 3, y - 2, PT_DLAY);
    temp_grid[y - 2][x - 3] = 1500;       /* delay 150 кадров */
    set_cell(x - 3, y - 1, PT_DLAY);
    temp_grid[y - 1][x - 3] = 400;        /* delay 40 кадров */
    set_cell(x - 3, y + 1, PT_DLAY);
    temp_grid[y + 1][x - 3] = 900;        /* delay 90 кадров */
    set_cell(x - 2, y, PT_NSCN);          /* эхо (искра DLAY) */
    set_cell(x - 1, y - 1, PT_METL);      /* провод эха ко входу (по диагонали) */
}

/* Модуль вентиля: входы - NSCN-приёмники слева/справа (каналы chL/chR,
 * 0 - входа нет), выходы - METL-клетки вверх/вниз (у NOTG - вправо),
 * отправитель канала chOut - WIFI-клетка рядом с выходом. */
static void comp_gate(int gx, int gy, mat_id_t type, int chL, int chR, int chOut)
{
    set_cell(gx, gy, type);
    if (type == PT_NOTG) {
        set_cell(gx + 1, gy, PT_METL);
        if (chOut) comp_wifi(gx + 2, gy - 1, chOut);
        if (chL) comp_recv(gx - 1, gy, chL, -1);
        return;
    }
    set_cell(gx, gy - 1, PT_METL);
    set_cell(gx, gy + 1, PT_METL);
    if (chOut) comp_wifi(gx, gy - 2, chOut);
    if (chL) comp_recv(gx - 1, gy, chL, -1);
    if (chR) comp_recv(gx + 1, gy, chR, +1);
}

/* Плашка индикатора: cols ламп в cols широких рядах, у каждой лампы
 * свой NSCN-приёмник сверху (и отправитель канала над ним) - все лампы
 * плашки греются одинаково. Рамка WL_WALL вокруг. Одна лампа на экране
 * Vita - точка, плашка видна издали. */
static void comp_lamp_bar(int lx, int top, int cols, int rows, int ch)
{
    int r, c, y;
    for (r = 0; r < rows; r++) {
        y = top + 2 + r * 3; /* ряд ламп; приёмник y-1, отправитель y-2 */
        for (c = 0; c < cols; c++) {
            set_cell(lx + c, y - 1, PT_NSCN);
            comp_wifi(lx + c, y - 2, ch);
            set_cell(lx + c, y, PT_LAMP);
        }
    }
    preset_rect(lx - 2, top - 1, lx + cols + 1, top - 1, PT_WL_WALL);
    preset_rect(lx - 2, top + rows * 3, lx + cols + 1, top + rows * 3, PT_WL_WALL);
    preset_rect(lx - 2, top - 1, lx - 2, top + rows * 3, PT_WL_WALL);
    preset_rect(lx + cols + 1, top - 1, lx + cols + 1, top + rows * 3, PT_WL_WALL);
}

/* Пиксельная цифра 3x5, масштаб x3 - заголовок пресета */
static void comp_digit(int x, int y, const char *const rows[5], mat_id_t t)
{
    int r, c, dr, dc;
    for (r = 0; r < 5; r++)
        for (c = 0; c < 3; c++)
            if (rows[r][c] == '1')
                for (dr = 0; dr < 3; dr++)
                    for (dc = 0; dc < 3; dc++)
                        set_cell(x + c * 3 + dc, y + r * 3 + dr, t);
}

static void preset_computer(void)
{
    static const int cxb[4] = { 170, 370, 570, 770 }; /* биты A1 A0 B1 B0 */
    const int pp00 = 25, pp01 = 26, pp10 = 27, pp11 = 28;
    const int c1n = 29, PN1 = 30, PN2 = 31, PN3 = 32;
    const int QA1 = 3, QA0 = 9, QB1 = 15, QB0 = 21; /* Q-каналы бит */
    int b;

    /* рамка на весь экран + разделители зон (входы / ядро / результат) */
    preset_rect(36, 36, 924, 39, PT_WL_WALL);
    preset_rect(36, 505, 924, 508, PT_WL_WALL);
    preset_rect(36, 36, 39, 508, PT_WL_WALL);
    preset_rect(921, 36, 924, 508, PT_WL_WALL);
    preset_rect(36, 186, 924, 189, PT_WL_WALL);
    preset_rect(36, 372, 924, 375, PT_WL_WALL);
    /* заголовок «2 x 2 =» */
    { static const char *const dg2[5] = { "111", "001", "111", "100", "111" };
      static const char *const dgx[5] = { "000", "101", "010", "101", "000" };
      static const char *const dge[5] = { "000", "111", "000", "111", "000" };
      comp_digit(438, 50, dg2, PT_GOLD);
      comp_digit(456, 50, dgx, PT_GOLD);
      comp_digit(474, 50, dg2, PT_GOLD);
      comp_digit(492, 50, dge, PT_GOLD); }

    /* SR-защёлки входных бит */
    for (b = 0; b < 4; b++) {
        int cx = cxb[b];
        int chS = b * 6 + 1, chR = b * 6 + 2, chQ = b * 6 + 3;
        int chQb = b * 6 + 4, chO1 = b * 6 + 5, chO2 = b * 6 + 6;
        comp_gate(cx - 12, 142, PT_ORG, 0, chQb, chO1);    /* ORG1: R + Qbar -> Q */
        comp_button_recv(cx - 13, 142, chR);
        comp_gate(cx + 12, 142, PT_NOTG, chO1, 0, chQ);    /* NOTG1: выход Q */
        comp_gate(cx - 12, 158, PT_ORG, 0, chQ, chO2);     /* ORG2: S + Q -> Qbar */
        comp_button_recv(cx - 13, 158, chS);
        comp_gate(cx + 12, 158, PT_NOTG, chO2, 0, chQb);   /* NOTG2: выход Qbar */
        /* кнопки: большие пластины SET (золото) слева и RESET (железо)
         * справа от защёлки; WIFI-отправители кнопки стоят по всему
         * периметру пластины - искра, поднесённая к любому её краю,
         * нажимает кнопку */
        preset_rect(cx - 58, 116, cx - 40, 176, PT_GOLD);
        preset_rect(cx + 40, 116, cx + 58, 176, PT_IRON);
        { int px, py;
          for (py = 115; py <= 177; py++) {
              comp_wifi(cx - 59, py, chS); comp_wifi(cx - 39, py, chS);
              comp_wifi(cx + 39, py, chR); comp_wifi(cx + 59, py, chR);
          }
          for (px = cx - 58; px <= cx - 40; px++) {
              comp_wifi(px, 115, chS); comp_wifi(px, 177, chS);
          }
          for (px = cx + 40; px <= cx + 58; px++) {
              comp_wifi(px, 115, chR); comp_wifi(px, 177, chR);
          } }
        /* индикатор-бита: плашка справа от защёлки показывает её значение */
        comp_lamp_bar(cx + 24, 140, 5, 2, chQ);
        /* начальное состояние бита - 0: искра на входе Qbar у ORG1 живёт
         * 100 кадров - защёлка успевает устояться до того, как NOTG1
         * успеет ложно сработать на первом импульсе */
        { sim_cell_t *pc = &cells[142][cx - 11];
          pc->type = PT_SPRK; pc->ctype = PT_NSCN; pc->life = 100;
          pc->vx = pc->vy = 0; }
    }

    /* ядро: частные произведения a0b0 a0b1 a1b0 a1b1 */
    comp_gate(140, 255, PT_ANDG, QA0, QB0, pp00);
    comp_gate(290, 255, PT_ANDG, QA0, QB1, pp01);
    comp_gate(440, 255, PT_ANDG, QA1, QB0, pp10);
    comp_gate(590, 255, PT_ANDG, QA1, QB1, pp11);
    /* сумма: P1 = pp01 XOR pp10, carry c1 = pp01 AND pp10,
     * P2 = pp11 XOR c1, P3 = pp11 AND c1 */
    comp_gate(290, 330, PT_XORG, pp01, pp10, PN1);
    comp_gate(440, 330, PT_ANDG, pp01, pp10, c1n);
    comp_gate(590, 330, PT_XORG, pp11, c1n, PN2);
    comp_gate(740, 330, PT_ANDG, pp11, c1n, PN3);

    /* результат плашками P3 P2 P1 P0 слева направо (как разряды числа):
     * P3 (8) P2 (4) P1 (2) P0 (1) */
    comp_lamp_bar(167, 428, 7, 3, PN3);
    comp_lamp_bar(367, 428, 7, 3, PN2);
    comp_lamp_bar(567, 428, 7, 3, PN1);
    comp_lamp_bar(767, 428, 7, 3, pp00);
}

void sim_preset(int id)
{
    sim_clear();
    switch (id) {
    case SIM_PRESET_HOUSE: preset_house(); break;
    case SIM_PRESET_FLAT:  preset_flat(); break;
    case SIM_PRESET_NPP:   preset_npp(); break;
    case SIM_PRESET_STEAM: preset_steam(); break;
    case SIM_PRESET_ICE: preset_ice(); break;
    case SIM_PRESET_RIFLE: preset_rifle(); break;
    case SIM_PRESET_COMP: preset_computer(); break;
    case SIM_PRESET_4CYL: preset_4cyl(); break;
    default: break;
    }
}

/*
 * Куда может шагнуть частица (упрощённая версия can_move из TPT только
 * для 6 материалов): пустая клетка или обмен с более лёгкими GAS/WATR.
 * Стены и всё остальное - нельзя.
 */
static int can_enter(int x, int y, mat_id_t mover)
{
    mat_id_t dest = (mat_id_t)cells[y][x].type;
    unsigned int df, mf;

    if (dest == PT_NONE)
        return 1;
    df = (unsigned int)dest < (unsigned int)PT_MAT_COUNT
             ? mat_flags[(unsigned int)dest] : 0;
    if (df & MF_WALL)
        return 0;
    mf = (unsigned int)mover < (unsigned int)PT_MAT_COUNT
             ? mat_flags[(unsigned int)mover] : 0;
    if (mf & MF_POWDER) {
        /* порошок тяжелее газов и тонет в воде/масле: меняемся местами */
        return dest == PT_GAS || dest == PT_SMKE || dest == PT_WATR || dest == PT_OIL ||
               dest == PT_FIRE; /* порошок проваливается сквозь пламя, не зависает на нём */
    }
    if (mf & MF_LIQUID) {
        if (dest == PT_GAS || dest == PT_SMKE)
            return 1;
        if (mover == PT_OIL && dest == PT_WATR)
            return 1; /* масло всплывает сквозь воду */
        /* тяжёлая жидкость тонет в лёгкой (вес по таблице эталона) */
        if ((df & MF_LIQUID) && (unsigned int)mover < (unsigned int)PT_MAT_COUNT &&
            mat_table[dest].weight < mat_table[mover].weight)
            return 1;
    }
    return 0;
}

static int try_move(int x, int y, int nx, int ny)
{
    sim_cell_t *src, *dst, tmp;

    if (!in_bounds(nx, ny) || !can_enter(nx, ny, (mat_id_t)cells[y][x].type))
        return 0;

    src = &cells[y][x];
    dst = &cells[ny][nx];
    tmp = *src;
    { int16_t tt = temp_grid[y][x]; temp_grid[y][x] = temp_grid[ny][nx]; temp_grid[ny][nx] = tt; } /* температура едет с частицей */
    if (dst->type != PT_NONE) {
        *src = *dst; /* обмен с газом/водой */
    } else {
        src->type = PT_NONE;
        src->life = 0;
    }
    src->update_frame = frame_id;
    *dst = tmp;
    dst->update_frame = frame_id; /* не обрабатывать ещё раз в этом кадре */
    mark_active(x, y);
    mark_active(nx, ny);
    return 1;
}

static void update_iron(int x, int y)
{
    /* эталон IRON.cpp: коррозия в BMTL от SALT/SLTW/WATR/O2/LO2 (не при искре) */
    sim_cell_t *cell = &cells[y][x];
    int dx, dy, brk = 0;
    if (cell->life != 0)
        return; /* кулдаун искры: ржавчины нет */
    for (dy = -1; dy <= 1 && !brk; dy++) {
        for (dx = -1; dx <= 1 && !brk; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t nt;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            brk = (nt == PT_SALT && rng_chance(1, 47)) ||
                  (nt == PT_SLTW && rng_chance(1, 67)) ||
                  (nt == PT_WATR && rng_chance(1, 1200)) ||
                  (nt == PT_O2 && rng_chance(1, 250)) ||
                  (nt == PT_LO2);
            if (nt == PT_SALT || nt == PT_SLTW || nt == PT_WATR || nt == PT_O2 || nt == PT_LO2)
                mark_active(x, y); /* тайл не спит у коррозийной среды */
        }
    }
    if (brk) {
        set_cell(x, y, PT_BMTL);
        cells[y][x].life = (int16_t)(20 + (int)(rng_next() % 10u)); /* tmp 20..29 */
        cells[y][x].update_frame = frame_id;
    }
}

static void update_sand(int x, int y)
{
    mat_id_t self = (mat_id_t)cells[y][x].type;
    int dir;


    /* Быстрый отказ: внизу и по диагоналям всё неподвижно занято. */
    if (y + 1 >= SIM_HEIGHT)
        return;
    if (!can_enter(x, y + 1, self) &&
        (x == 0 || !can_enter(x - 1, y + 1, self)) &&
        (x == SIM_WIDTH - 1 || !can_enter(x + 1, y + 1, self)))
        return;
    dir = dir_coin(x, y);
    if (try_move(x, y, x, y + 1))
        return;
    if (try_move(x, y, x + dir, y + 1))
        return;
    try_move(x, y, x - dir, y + 1);
}

static void ignite_cell(int x, int y, int delay); /* fwd: нужна update_water */
static int fuse_delay(mat_id_t t);

static void update_water(int x, int y)
{
    mat_id_t self = (mat_id_t)cells[y][x].type;
    int dir;

    if (self == PT_SLTW && (((frame_id + (uint32_t)x * 31u + (uint32_t)y * 17u) % 2u) != 0))
        return; /* вязкость: солёная вода течёт вдвое медленнее воды */

    if (self == PT_WATR) {
        /* эталон WATR.update: рубидий в воде вспыхивает (RBDM/LRBD взрываются) */
        int dx, dy;
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                if ((nt == PT_RBDM || nt == PT_LRBD) && rng_chance(1, 60)) {
                    ignite_cell(nx, ny, fuse_delay(nt));
                    set_cell(x, y, PT_FIRE);
                    cells[y][x].update_frame = frame_id;
                    return;
                }
            }
    }

    /* Быстрый отказ: все 5 соседей заняты неподвижным. */
    if (y + 1 < SIM_HEIGHT &&
        !can_enter(x, y + 1, self) &&
        (x == 0 || !can_enter(x - 1, y + 1, self)) &&
        (x == SIM_WIDTH - 1 || !can_enter(x + 1, y + 1, self)) &&
        (x == 0 || !can_enter(x - 1, y, self)) &&
        (x == SIM_WIDTH - 1 || !can_enter(x + 1, y, self)))
        return;
    dir = dir_coin(x, y);
    if (try_move(x, y, x, y + 1))
        return;
    if (try_move(x, y, x + dir, y + 1))
        return;
    if (try_move(x, y, x - dir, y + 1))
        return;
    if (try_move(x, y, x + dir, y))
        return;
    try_move(x, y, x - dir, y); /* растекание вбок: 1 клетка за кадр */
}

static void update_gas(int x, int y)
{
    static const int dirs[4][2] = { {0, -1}, {1, 0}, {-1, 0}, {0, 1} };
    int dir = dir_coin(x, y);
    int start, k;

    if (try_move(x, y, x, y - 1))
        return;
    if (try_move(x, y, x + dir, y - 1))
        return;
    /* Диффузия: соседи в случайном порядке (начиная со случайного). */
    start = (int)(((uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
                     (uint32_t)frame_id * 974634721u) >> 16) & 3;
    for (k = 0; k < 4; k++) {
        int d = (start + k) % 4;
        if (try_move(x, y, x + dirs[d][0], y + dirs[d][1]))
            return;
    }
}

static void update_fire(int x, int y)
{
    sim_cell_t *cell = &cells[y][x];
    int dir = dir_coin(x, y);

    /* эталон FIRE: пламя с tmp-битами H2|O2 (оба) превращается в пар */
    if ((cell->vx & 3) == 3) {
        set_cell(x, y, PT_WTRV);
        cells[y][x].ctype = PT_FIRE;
        cells[y][x].update_frame = frame_id;
        return;
    }
    int dx, dy;

    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            mat_id_t nb;
            if ((dx == 0 && dy == 0) || !in_bounds(x + dx, y + dy))
                continue;
            nb = (mat_id_t)cells[y + dy][x + dx].type;
            if (nb == PT_WATR) { /* FIRE гаснет в WATR */
                kill_cell(x, y);
                return;
            }
            if ((unsigned int)nb < (unsigned int)PT_MAT_COUNT && mat_flammable[nb] > 0 &&
                !is_explosive_type_raw(nb) &&
                rng_chance(mat_flammable[nb] + pv_at(x + dx, y + dy), 1000))
                set_cell(x + dx, y + dy, PT_FIRE); /* эталон: шанс (Flammable + pv*10)/1000; взрывчатка - только фитиль */
            else if ((unsigned int)nb < (unsigned int)PT_MAT_COUNT &&
                     (mat_flammable[nb] > 0 || nb == PT_COAL) &&
                     !is_explosive_type_raw(nb)) {
                /* пламя греет топливо под собой: уголь вспыхнет, когда нагреется */
                int nt2 = temp_grid[y + dy][x + dx];
                temp_grid[y + dy][x + dx] = (int16_t)(nt2 + (15000 - nt2) / 8);
            }
        }
    }

    /* Жизнь убывает каждый кадр, движется FIRE или нет (иначе огонь,
     * долетев до потолка, жил бы вечно). */
    if (--cell->life <= 0) { /* выгорела */
        if (temp_grid[y][x] < 3518) { /* эталон: FIRE life<=1 и temp<625K -> SMKE */
            int16_t tp = temp_grid[y][x];
            set_cell(x, y, PT_SMKE);
            temp_grid[y][x] = tp;
            cells[y][x].life = (int16_t)(250 + (int)(rng_next() % 20u));
            cells[y][x].update_frame = frame_id;
            return;
        }
        kill_cell(x, y);
        /* продукты горения: иногда позади пламени остаётся углекислый газ */
        if (rng_chance(1, 3)) {
            if (in_bounds(x, y - 1) && (mat_id_t)cells[y - 1][x].type == PT_NONE)
                set_cell(x, y - 1, PT_CO2);
            else if ((mat_id_t)cells[y][x].type == PT_NONE)
                set_cell(x, y, PT_CO2);
        }
        return;
    }

    if (try_move(x, y, x, y - 1))
        return;
    if (try_move(x, y, x + dir, y - 1))
        return;
    if (try_move(x, y, x + dir, y))
        return;
    try_move(x, y, x - dir, y);
}


/* --- Расширенная физика: порошки, жидкости, взрывчатка, ядерка, искры --- */

static int neighbor_is_type(int x, int y, mat_id_t want)
{
    int dx, dy;
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++) {
            if ((dx || dy) && in_bounds(x + dx, y + dy) &&
                (mat_id_t)cells[y + dy][x + dx].type == want)
                return 1;
        }
    return 0;
}

static int neighbor_is_heat(int x, int y)
{
    int dx, dy;
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++) {
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(x + dx, y + dy))
                continue;
            t = (mat_id_t)cells[y + dy][x + dx].type;
            if (t == PT_FIRE || t == PT_LAVA || t == PT_SPRK || t == PT_PLSM)
                return 1;
        }
    return 0;
}

static void kill_cell(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    if (is_gol_type((mat_id_t)c->type))
        gol_count--;
    c->type = PT_NONE;
    c->life = 0;
    c->vx = 0;
    c->vy = 0;
    c->ctype = PT_NONE;
    mark_active(x, y);
}

/* --- GAS / DEUT по эталону --- */

static void pv_add_at(int x, int y, int d); /* fwd: определение ниже по файлу */
static const int8_t dd8[8][2] = { {0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1} };

/* Попытка создать частицу в соседней пустой клетке (замена photon-слоя эталона) */
static int spawn_neighbor_particle(int x, int y, mat_id_t t, int16_t temp)
{
    int k;
    for (k = 0; k < 8; k++) {
        int nx = x + dd8[k][0], ny = y + dd8[k][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE) {
            set_cell(nx, ny, t);
            temp_grid[ny][nx] = temp;
            return 1;
        }
    }
    return 0;
}

/* H2: горение с FIRE/PLSM/LAVA (эталон H2.cpp), синтез с DESL при давлении,
 * экстремальная трансмутация в NBLE при высоком темп./давлении */
static void update_h2(int x, int y)
{
    int dx, dy, pv = pv_at(x, y), tp = temp_grid[y][x];
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (pv > 80 && t == PT_DESL) {
                /* эталон: H2 + DESL при pv>8 -> OIL + WATR */
                set_cell(nx, ny, PT_WATR);
                cells[ny][nx].update_frame = frame_id;
                set_cell(x, y, PT_OIL);
                cells[y][x].update_frame = frame_id;
                return;
            }
            if (pv > 450) {
                if (temp_grid[ny][nx] > 20000)
                    continue; /* эталон: при pv>45 горячего соседа не трогаем */
            } else if (t == PT_FIRE) {
                /* эталон: H2 + FIRE -> 2xFIRE (tmp бит 1) */
                temp_grid[ny][nx] = (cells[ny][nx].vx & 2) ? 30000 : 22000;
                cells[ny][nx].vx |= 1;
                set_cell(x, y, PT_FIRE);
                cells[y][x].vx |= 1;
                cells[y][x].update_frame = frame_id;
                pv_add_at(x, y, 30); /* v32: сгорание даёт импульс давления */
                return;
            } else if (t == PT_SPRK) {
                /* v32: искра поджигает водород (свеча зажигания ДВС) */
                set_cell(x, y, PT_FIRE);
                cells[y][x].vx |= 1;
                cells[y][x].update_frame = frame_id;
                pv_add_at(x, y, 30);
                return;
            } else if (t == PT_PLSM ||
                       (t == PT_LAVA && cells[ny][nx].ctype != PT_BMTL)) {
                /* эталон: H2 + PLSM/LAVA(не BMTL) -> FIRE (tmp бит 1) */
                set_cell(x, y, PT_FIRE);
                cells[y][x].vx |= 1;
                cells[y][x].update_frame = frame_id;
                pv_add_at(x, y, 30);
                return;
            }
        }
    }
    if (tp > 20000 && pv > 500 && rng_chance(1, 5)) {
        /* эталон: H2 -> NBLE + NEUT + PHOT (+ELEC/PLSM) при 2273K и pv>50 */
        set_cell(x, y, PT_NBLE);
        temp_grid[y][x] = (int16_t)(tp + 7500 > 30000 ? 30000 : tp + 7500);
        spawn_neighbor_particle(x, y, PT_NEUT, (int16_t)tp);
        if (rng_chance(1, 10))
            spawn_neighbor_particle(x, y, PT_ELEC, (int16_t)tp);
        spawn_neighbor_particle(x, y, PT_PHOT, (int16_t)tp);
        spawn_neighbor_particle(x, y, PT_PLSM, (int16_t)tp);
        pv_add_at(x, y, 300);
        return;
    }
    update_gas(x, y);
}

/* O2: подкармливает FIRE, от PLSM вспыхивает сам (эталон O2.cpp).
 * Экстремум с гравитацией не моделируем (нет поля гравитации). */
static void update_o2(int x, int y)
{
    int dx, dy;
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_FIRE) {
                /* эталон: O2 + FIRE -> 2xFIRE (tmp бит 2) */
                temp_grid[ny][nx] = (cells[ny][nx].vx & 1) ? 30000 : temp_grid[ny][nx];
                cells[ny][nx].vx |= 2;
                set_cell(x, y, PT_FIRE);
                cells[y][x].vx |= 2;
                cells[y][x].update_frame = frame_id;
                return;
            } else if (t == PT_PLSM) {
                /* эталон: O2 + PLSM -> FIRE (tmp бит 2) */
                set_cell(x, y, PT_FIRE);
                cells[y][x].vx |= 2;
                cells[y][x].update_frame = frame_id;
                return;
            }
        }
    }
    update_gas(x, y);
}

/* CO2: гасит FIRE, с водой даёт CBNW (эталон CO2.cpp) */
static void update_co2(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, pv = pv_at(x, y), tp = temp_grid[y][x];
    mark_active(x, y);
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_NONE) {
                /* эталон: CO2(ctype=5) изредка выделяет WATR в пустоте */
                if (c->ctype == 5 && rng_chance(1, 2000)) {
                    set_cell(nx, ny, PT_WATR);
                    cells[ny][nx].update_frame = frame_id;
                    c = &cells[y][x];
                    c->ctype = 0;
                }
                continue;
            }
            if (t == PT_FIRE) {
                /* эталон: CO2 гасит FIRE (сама гибнет с шансом 1/30) */
                kill_cell(nx, ny);
                if (rng_chance(1, 30)) {
                    kill_cell(x, y);
                    return;
                }
            } else if ((t == PT_WATR || t == PT_DSTW) && rng_chance(1, 50)) {
                /* эталон: CO2 + WATR/DSTW -> CBNW (ctype=5: сама становится WATR) */
                set_cell(nx, ny, PT_CBNW);
                cells[ny][nx].update_frame = frame_id;
                if (c->ctype == 5) {
                    set_cell(x, y, PT_WATR);
                    cells[y][x].update_frame = frame_id;
                } else {
                    kill_cell(x, y);
                }
                return;
            }
        }
    }
    if (tp > 25000 && pv > 2000 && rng_chance(1, 5)) {
        /* эталон (порог 9773K недостижим в нашей сетке): CO2 -> O2 + NEUT */
        set_cell(x, y, PT_O2);
        temp_grid[y][x] = 30000;
        spawn_neighbor_particle(x, y, PT_NEUT, 30000);
        if (rng_chance(1, 50))
            spawn_neighbor_particle(x, y, PT_ELEC, 30000);
        pv_add_at(x, y, 1000);
        return;
    }
    update_gas(x, y);
}

/* NBLE: инертен; экстремум при высоком темп./давлении -> CO2 + частицы */
static void update_nble(int x, int y)
{
    int tp = temp_grid[y][x];
    mark_active(x, y);
    if (tp > 25000 && pv_at(x, y) > 1000 && rng_chance(1, 5)) {
        /* эталон (порог 5273K недостижим): NBLE -> CO2 + NEUT + PHOT */
        set_cell(x, y, PT_CO2);
        temp_grid[y][x] = (int16_t)(tp + 17500 > 30000 ? 30000 : tp + 17500);
        spawn_neighbor_particle(x, y, PT_NEUT, (int16_t)tp);
        if (rng_chance(1, 25))
            spawn_neighbor_particle(x, y, PT_ELEC, (int16_t)tp);
        spawn_neighbor_particle(x, y, PT_PHOT, (int16_t)tp);
        spawn_neighbor_particle(x, y, PT_PLSM, (int16_t)tp);
        pv_add_at(x, y, 500);
        return;
    }
    update_gas(x, y);
}

/* ELEC: летящая частица (эталон ELEC.cpp): электролиз воды, искры на
 * проводниках, водород из нейтронов/протонов, угольки на стекле */
static void update_elec(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, mytemp;
    if (c->life == 0)
        c->life = 600;
    if (--c->life <= 0) { kill_cell(x, y); return; }
    mark_active(x, y);
    mytemp = temp_grid[y][x];
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t t;
            if (!in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            if (t == PT_ELEC)
                continue;
            switch (t) {
            case PT_GLAS: {
                /* эталон: ELEC + GLAS -> угольки EMBR вокруг + ELEC гибнет */
                int ax, ay;
                for (ay = -1; ay <= 1; ay++)
                    for (ax = -1; ax <= 1; ax++) {
                        int ex = nx + ax, ey = ny + ay;
                        if (in_bounds(ex, ey) && (mat_id_t)cells[ey][ex].type == PT_NONE) {
                            set_cell(ex, ey, PT_EMBR);
                            cells[ey][ex].life = 50;
                            temp_grid[ey][ex] = (int16_t)(mytemp * 4 / 5);
                        }
                    }
                kill_cell(x, y);
                return;
            }
            case PT_LCRY:
                o->life = (int16_t)(5 + (int)(rng_next() % 5u)); /* эталон: tmp2 = 5..9 */
                break;
            case PT_WATR: case PT_DSTW: case PT_SLTW: case PT_CBNW: {
                /* эталон: электролиз -> O2 (1/3) или H2 */
                int16_t nt2 = temp_grid[ny][nx];
                set_cell(nx, ny, rng_chance(1, 3) ? PT_O2 : PT_H2);
                temp_grid[ny][nx] = nt2;
                cells[ny][nx].update_frame = frame_id;
                kill_cell(x, y);
                return;
            }
            case PT_PROT:
                if (o->ctype & 1)
                    break;
                /* эталон: ELEC + PROT -> H2 (fallthrough в NEUT) */
            case PT_NEUT: {
                int16_t nt2 = temp_grid[ny][nx];
                set_cell(nx, ny, PT_H2);
                temp_grid[ny][nx] = nt2;
                cells[ny][nx].life = 0;
                cells[ny][nx].ctype = 0;
                cells[ny][nx].update_frame = frame_id;
                kill_cell(x, y);
                return;
            }
            case PT_DEUT:
                /* эталон: ELEC разряжается в DEUT (life+1, temp->0K) */
                if (o->life < 6000)
                    o->life++;
                temp_grid[ny][nx] = -2730;
                kill_cell(x, y);
                return;
            case PT_EXOT:
                o->life = 1000;
                break;
            case PT_RSST:
                /* эталон: ELEC уничтожает RSST */
                kill_cell(nx, ny);
                kill_cell(x, y);
                return;
            default:
                if ((unsigned)t < (unsigned)PT_MAT_COUNT && is_conductor_type(t) &&
                    !(t == PT_NBLE && mytemp >= 20000)) {
                    /* эталон: ELEC + проводник -> SPRK на проводнике */
                    int16_t nt2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_SPRK);
                    cells[ny][nx].ctype = t;
                    cells[ny][nx].life = 4;
                    temp_grid[ny][nx] = nt2;
                    cells[ny][nx].update_frame = frame_id;
                    kill_cell(x, y);
                    return;
                }
                break;
            }
        }
    }
    /* движение, как у фотона, но о твёрдое не умираем - меняем направление */
    c = &cells[y][x];
    if (c->vx == 0 && c->vy == 0) {
        int d = (int)(rng_next() % 8u);
        c->vx = dd8[d][0];
        c->vy = dd8[d][1];
    }
    {
        int nx = x + c->vx, ny = y + c->vy;
        mat_id_t t;
        if (!in_bounds(nx, ny)) {
            c->vx = (int8_t)-c->vx;
            c->vy = (int8_t)-c->vy;
            return;
        }
        t = (mat_id_t)cells[ny][nx].type;
        if (t == PT_NONE || (unsigned)t < (unsigned)PT_MAT_COUNT &&
            (mat_table[t].state == MAT_STATE_GAS || mat_table[t].state == MAT_STATE_LIQUID)) {
            sim_cell_t tmp = *c;
            int16_t tt = temp_grid[y][x];
            if (t != PT_NONE) {
                sim_cell_t back = cells[ny][nx];
                int16_t tb = temp_grid[ny][nx];
                cells[ny][nx] = tmp;
                cells[y][x] = back;
                temp_grid[ny][nx] = tt;
                temp_grid[y][x] = tb;
            } else {
                cells[ny][nx] = tmp;
                cells[y][x].type = PT_NONE;
                cells[y][x].life = 0;
                cells[y][x].vx = cells[y][x].vy = 0;
                cells[y][x].ctype = PT_NONE;
                temp_grid[ny][nx] = tt;
                temp_grid[y][x] = 220;
            }
            cells[ny][nx].update_frame = frame_id;
            cells[y][x].update_frame = frame_id;
            mark_active(x, y);
            mark_active(nx, ny);
        } else {
            int d = (int)(rng_next() % 8u); /* отскок: новое случайное направление */
            c->vx = dd8[d][0];
            c->vy = dd8[d][1];
        }
    }
}

/* BMTL: хрупкий металл (эталон BMTL.cpp): заражает METL/IRON, остыв - в BRMT */
static void update_bmtl(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy;
    if (c->life > 1) {
        mark_active(x, y);
        c->life--;
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t t;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                t = (mat_id_t)cells[ny][nx].type;
                if ((t == PT_METL || t == PT_IRON) && rng_chance(1, 100)) {
                    int16_t nt2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_BMTL);
                    temp_grid[ny][nx] = nt2;
                    cells[ny][nx].life = (c->life <= 7) ? 1
                        : (int16_t)(c->life - (int)(rng_next() % 5u));
                    cells[ny][nx].update_frame = frame_id;
                    mark_active(nx, ny);
                    if ((mat_id_t)cells[y][x].type != PT_BMTL)
                        return;
                    c = &cells[y][x];
                }
            }
        }
    } else if (c->life == 1) {
        mark_active(x, y); /* активная ржавчина: тайлу нельзя спать */
        if (rng_chance(1, 1000)) {
        /* эталон: BMTL с tmp=1 изредка становится BRMT */
        set_cell(x, y, PT_BRMT);
        cells[y][x].update_frame = frame_id;
        }
    }
}

/* GOLD: очищает BMTL в IRON, ловит искру на расстоянии 4, поглощает нейтрон */
static void update_gold(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int j;
    mark_active(x, y);
    for (j = 0; j < 8; j++) {
        int rx = (int)(rng_next() % 9u) - 4;
        int ry = (int)(rng_next() % 9u) - 4;
        int nx, ny;
        if ((rx == 0) == (ry == 0))
            continue; /* эталон: только осевые пробы */
        nx = x + rx; ny = y + ry;
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_BMTL &&
            cells[ny][nx].life > 0) {
            /* эталон: GOLD + BMTL -> GOLD + IRON */
            int16_t nt2 = temp_grid[ny][nx];
            set_cell(nx, ny, PT_IRON);
            temp_grid[ny][nx] = nt2;
            cells[ny][nx].life = 0;
            cells[ny][nx].update_frame = frame_id;
            mark_active(nx, ny);
        }
    }
    if (c->life == 0) {
        /* эталон: искра в 4 клетках по осям превращает GOLD в SPRK(ctype=GOLD) */
        static const int cx4[4] = { -4, 4, 0, 0 }, cy4[4] = { 0, 0, -4, 4 };
        for (j = 0; j < 4; j++) {
            int nx = x + cx4[j], ny = y + cy4[j];
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_SPRK &&
                cells[ny][nx].life > 0 && cells[ny][nx].life < 4) {
                int16_t nt2 = temp_grid[y][x];
                set_cell(x, y, PT_SPRK);
                cells[y][x].life = 4;
                cells[y][x].ctype = PT_GOLD;
                temp_grid[y][x] = nt2;
                cells[y][x].update_frame = frame_id;
                return;
            }
        }
    }
    /* эталон: соседний нейтрон - шанс 1/7, что GOLD его поглотит */
    {
        int dx, dy;
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && in_bounds(nx, ny) &&
                    (mat_id_t)cells[ny][nx].type == PT_NEUT && rng_chance(1, 7))
                    kill_cell(nx, ny);
            }
    }
}

/* BRMT: горячий (>250C) превращает BREC <-> себя в THRM (эталон BRMT.cpp) */
static void update_brmt(int x, int y)
{
    int tp = temp_grid[y][x], dx, dy, denom;
    if (tp <= 2500)
        return;
    mark_active(x, y);
    denom = 1000 + (tp - 2500) / 5; /* tempFactor эталона */
    if (denom < 2)
        denom = 2;
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if ((dx || dy) && in_bounds(nx, ny) &&
                (mat_id_t)cells[ny][nx].type == PT_BREC && rng_chance(1, denom)) {
                if (rng_chance(1, 2)) {
                    int16_t nt2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_THRM);
                    temp_grid[ny][nx] = nt2;
                    cells[ny][nx].update_frame = frame_id;
                } else {
                    set_cell(x, y, PT_THRM);
                    temp_grid[y][x] = (int16_t)tp;
                    cells[y][x].update_frame = frame_id;
                    return;
                }
            }
        }
    }
}

/* CRMC: вакуум (pv < -30) превращает в CLST (эталон CRMC.cpp) */
static void update_crmc(int x, int y)
{
    if (pv_at(x, y) < -300) {
        int16_t tp = temp_grid[y][x];
        set_cell(x, y, PT_CLST);
        temp_grid[y][x] = tp;
        cells[y][x].update_frame = frame_id;
    }
}

/* PTNM: платина-катализатор (эталон PTNM.cpp). Быстрая проводимость как GOLD,
 * щиты растут от контакта, ISOZ/ISZS -> PLUT+PHOT, температурные реакции
 * (GAS->INSL, BREC->EXOT, SMKE->CO2, RSST->BIZR), H2/WTRV-фокусы. */
static void update_ptnm(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int hx = -1, hy = -1, wx = -1, wy = -1;
    int dx, dy, k;
    static const int ax4[4][2] = { {-4,0},{4,0},{0,-4},{0,4} };
    mark_active(x, y);
    /* быстрая проводимость: искра на осях +-4 с life 1..3 */
    if (!c->life) {
        for (k = 0; k < 4; k++) {
            int nx = x + ax4[k][0], ny = y + ax4[k][1];
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_SPRK &&
                cells[ny][nx].life >= 1 && cells[ny][nx].life < 4) {
                int16_t tp = temp_grid[y][x];
                set_cell(x, y, PT_SPRK);
                temp_grid[y][x] = tp;
                cells[y][x].life = 4;
                cells[y][x].ctype = PT_PTNM;
                cells[y][x].update_frame = frame_id;
                return;
            }
        }
    }
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t nt;
            int16_t tp2;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            if (nt == PT_H2 && hx < 0) { hx = nx; hy = ny; }
            if (nt == PT_WTRV && wx < 0) { wx = nx; wy = ny; }
            /* щиты растут мгновенно от контакта */
            if (!cells[ny][nx].life &&
                (nt == PT_SHLD1 || nt == PT_SHLD2 || nt == PT_SHLD3)) {
                mat_id_t nxt = (mat_id_t)((int)nt + 1);
                tp2 = temp_grid[ny][nx];
                set_cell(nx, ny, nxt);
                temp_grid[ny][nx] = tp2;
                cells[ny][nx].life = 7;
                cells[ny][nx].update_frame = frame_id;
                continue;
            }
            /* PTNM + ISZS/ISOZ -> PTNM + PLUT + PHOT */
            if (nt == PT_ISZS || nt == PT_ISOZ) {
                tp2 = temp_grid[ny][nx];
                set_cell(nx, ny, PT_PLUT);
                temp_grid[ny][nx] = tp2;
                cells[ny][nx].update_frame = frame_id;
                spawn_neighbor_particle(nx, ny, PT_PHOT, tp2);
                continue;
            }
            /* температурные реакции: prob = (tempK/(1500C+273.15))^2 */
            {
                int tk = temp_grid[y][x] + 2731;
                int pn = (int)((long long)tk * tk * 1000 / (177315LL * 177315LL / 100));
                /* tk^2*1000/(1773.15^2*100): при tk=17731 -> 1000 */
                if (pn > 1000) pn = 1000;
                if (pn > 0 && rng_chance(pn, 1000)) {
                    if (nt == PT_GAS && temp_grid[ny][nx] >= 2000 && pv_at(nx, ny) > 20) {
                        set_cell(nx, ny, PT_INSL);
                        cells[ny][nx].update_frame = frame_id;
                        temp_grid[y][x] = (int16_t)(temp_grid[y][x] + 600 > 30000 ? 30000 : temp_grid[y][x] + 600);
                    } else if (nt == PT_BREC && temp_grid[ny][nx] > 10000 && pv_at(nx, ny) > 500) {
                        tp2 = temp_grid[ny][nx];
                        set_cell(nx, ny, PT_EXOT);
                        temp_grid[ny][nx] = (int16_t)(tp2 - 300);
                        cells[ny][nx].update_frame = frame_id;
                        temp_grid[y][x] = (int16_t)(temp_grid[y][x] - 300);
                    } else if (nt == PT_SMKE) {
                        tp2 = temp_grid[ny][nx];
                        set_cell(nx, ny, PT_CO2);
                        temp_grid[ny][nx] = tp2;
                        cells[ny][nx].update_frame = frame_id;
                    } else if (nt == PT_RSST) {
                        tp2 = temp_grid[ny][nx];
                        set_cell(nx, ny, PT_BIZR);
                        temp_grid[ny][nx] = tp2;
                        cells[ny][nx].update_frame = frame_id;
                    }
                }
            }
        }
    }
    /* водородные реакции (нужен второй участник рядом с плаatinой) */
    if (hx >= 0) {
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                int16_t tp2;
                if (!(dx || dy) || !in_bounds(nx, ny) || (nx == hx && ny == hy))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                if (nt == PT_DESL) {
                    /* PTNM + H2 + DESL -> PTNM + OIL + WATR */
                    tp2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_WATR);
                    temp_grid[ny][nx] = tp2;
                    cells[ny][nx].update_frame = frame_id;
                    tp2 = temp_grid[hy][hx];
                    set_cell(hx, hy, PT_OIL);
                    temp_grid[hy][hx] = tp2;
                    cells[hy][hx].update_frame = frame_id;
                    return;
                }
                if (nt == PT_O2 && !c->life) {
                    /* PTNM + H2 + O2 -> PTNM(SPRK) + 2xDSTW */
                    tp2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_DSTW);
                    temp_grid[ny][nx] = (int16_t)(tp2 + 500);
                    cells[ny][nx].update_frame = frame_id;
                    tp2 = temp_grid[hy][hx];
                    set_cell(hx, hy, PT_DSTW);
                    temp_grid[hy][hx] = (int16_t)(tp2 + 500);
                    cells[hy][hx].update_frame = frame_id;
                    tp2 = temp_grid[y][x];
                    set_cell(x, y, PT_SPRK);
                    temp_grid[y][x] = tp2;
                    cells[y][x].life = 4;
                    cells[y][x].ctype = PT_PTNM;
                    cells[y][x].update_frame = frame_id;
                    return;
                }
                if (nt == PT_H2 && rng_chance(1, 1000) &&
                    temp_grid[ny][nx] > 5000 && temp_grid[hy][hx] > 5000) {
                    /* холодный синтез: PTNM + 2xH2 -> NBLE + NEUT + PHOT(+ELEC) */
                    tp2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_NBLE);
                    temp_grid[ny][nx] = (int16_t)(tp2 + 10000 > 30000 ? 30000 : tp2 + 10000);
                    cells[ny][nx].update_frame = frame_id;
                    tp2 = temp_grid[hy][hx];
                    set_cell(hx, hy, PT_NEUT);
                    temp_grid[hy][hx] = (int16_t)(tp2 + 10000 > 30000 ? 30000 : tp2 + 10000);
                    cells[hy][hx].update_frame = frame_id;
                    pv_add_at(nx, ny, 1000);
                    spawn_neighbor_particle(nx, ny, PT_PHOT, temp_grid[ny][nx]);
                    if (rng_chance(1, 10))
                        spawn_neighbor_particle(nx, ny, PT_ELEC, temp_grid[ny][nx]);
                    return;
                }
            }
        }
    }
    /* PTNM + WTRV + BCOL -> PTNM + OIL (пар убит) при >200C и pv>7 */
    if (wx >= 0) {
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                if ((mat_id_t)cells[ny][nx].type == PT_BCOL &&
                    temp_grid[ny][nx] > 2000 && temp_grid[wy][wx] > 2000 && pv_at(nx, ny) > 70) {
                    int16_t tp2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_OIL);
                    temp_grid[ny][nx] = tp2;
                    cells[ny][nx].update_frame = frame_id;
                    kill_cell(wx, wy);
                    return;
                }
            }
        }
    }
}

/* THRM: у огня/плазмы/лавы изредка плавится в LAVA(BMTL) (эталон FIRE.cpp) */
static void update_thrm(int x, int y)
{
    int dx, dy;
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_FIRE || t == PT_PLSM || t == PT_LAVA) {
                int16_t tp = temp_grid[y][x];
                set_cell(x, y, PT_LAVA);
                temp_grid[y][x] = 29990; /* 3500K упирается в наш кап 30000 */
                cells[y][x].update_frame = frame_id;
                if (rng_chance(1, 500)) {
                    cells[y][x].ctype = PT_BMTL;
                } else {
                    cells[y][x].ctype = PT_THRM;
                    cells[y][x].life = 400;
                    cells[y][x].vx = 20; /* эталон tmp=20 */
                }
                (void)tp;
                pv_add_at(nx, ny, 500);
                mark_active(x, y);
                return;
            }
        }
    }
}

/* LITH: литий (эталон LITH.cpp). vx=hydrogenation, vy=carbonation,
 * life=burnTimer (PROP_LIFE_DEC: >1000 - фитиль взрыва, иначе кулдаун),
 * ctype=storedEnergy (батарея PSCN/NSCN). */
static void update_lith(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, charged = 0, discharged = 0, trade;
    mark_active(x, y);
    if ((int16_t)c->ctype < 0)
        c->ctype = 0;
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t nt;
            sim_cell_t *o;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            nt = (mat_id_t)o->type;
            if (nt == PT_NONE) {
                if (c->life > 1012 && rng_chance(1, 10)) {
                    set_cell(nx, ny, PT_FIRE); /* LITH -> LITH + FIRE */
                    cells[ny][nx].update_frame = frame_id;
                }
                continue;
            }
            switch (nt) {
            case PT_SLTW: case PT_WTRV: case PT_WATR: case PT_DSTW: case PT_CBNW: {
                int16_t tp2 = temp_grid[ny][nx];
                if (c->life > 1016) {
                    /* LITH + вода -> LITH + WTRV (440K) */
                    set_cell(nx, ny, PT_WTRV);
                    temp_grid[ny][nx] = 1668;
                    cells[ny][nx].update_frame = frame_id;
                    continue;
                }
                if ((int)c->vx + (int)c->vy >= 10)
                    continue;
                /* LITH + вода -> LITH + H2 */
                set_cell(nx, ny, PT_H2);
                temp_grid[ny][nx] = tp2;
                cells[ny][nx].update_frame = frame_id;
                if (temp_grid[y][x] > 1668) { /* >440K */
                    int st = (int16_t)c->ctype;
                    c->life = (int16_t)(1024 + (st > 24 ? 96 : st * 4));
                    c->vx = 10;
                } else {
                    int st = (int16_t)c->ctype;
                    int nt2 = temp_grid[y][x] + 204 + st * st * 15;
                    temp_grid[y][x] = (int16_t)(nt2 > 30000 ? 30000 : nt2);
                    c->vx++;
                }
                break; }
            case PT_CO2:
                if ((int)c->vx + (int)c->vy >= 10)
                    continue;
                kill_cell(nx, ny);
                c->vy++;
                break;
            case PT_SPRK:
                if (o->ctype == PT_INSL || o->ctype == PT_RSSS)
                    break;
                if ((int)c->vx + (int)c->vy >= 5)
                    break;
                if (o->ctype == PT_PSCN && o->life == 3 && !charged && !c->life)
                    charged = 1;
                break;
            case PT_NSCN:
                if (o->ctype == PT_INSL || o->ctype == PT_RSSS)
                    break;
                if (!o->life && (int16_t)c->ctype > 0 && !c->life) {
                    set_cell(nx, ny, PT_SPRK);
                    cells[ny][nx].life = 4;
                    cells[ny][nx].ctype = PT_NSCN;
                    cells[ny][nx].update_frame = frame_id;
                    discharged = 1;
                }
                break;
            case PT_FIRE:
                if (temp_grid[y][x] > 1668 && rng_chance(1, 40) && c->vx < 6) {
                    c->life = 1013;
                    c->vx++;
                }
                break;
            case PT_O2:
                if (c->life > 1000 && rng_chance(1, 10)) {
                    /* LITH + O2 -> 2xPLSM */
                    int16_t tp2 = temp_grid[y][x];
                    set_cell(x, y, PT_PLSM);
                    temp_grid[y][x] = tp2;
                    cells[y][x].update_frame = frame_id;
                    tp2 = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_PLSM);
                    temp_grid[ny][nx] = tp2;
                    cells[ny][nx].update_frame = frame_id;
                    pv_add_at(x, y, 40);
                    return;
                }
                break;
            default:
                break;
            }
        }
    }
    if (charged) {
        c->ctype = (uint16_t)(int16_t)((int16_t)c->ctype + 1);
        c->life = 8;
    }
    if (discharged) {
        c->ctype = (uint16_t)(int16_t)((int16_t)c->ctype - 1);
        c->life = 8;
    }
    /* 9 трейдов энергии с соседним LITH в радиусе 3 */
    for (trade = 0; trade < 9; trade++) {
        int nx = x + (int)(rng_next() % 7u) - 3;
        int ny = y + (int)(rng_next() % 7u) - 3;
        sim_cell_t *o;
        if (!(nx != x || ny != y) || !in_bounds(nx, ny))
            continue;
        if ((mat_id_t)cells[ny][nx].type != PT_LITH)
            continue;
        o = &cells[ny][nx];
        if (c->life < 1000 && (int16_t)c->ctype > 90 && o->life > 1000)
            c->life = 1024;
        if ((int16_t)c->ctype > (int16_t)o->ctype) {
            int tr = (int16_t)c->ctype - (int16_t)o->ctype;
            tr -= tr / 2;
            o->ctype = (uint16_t)(int16_t)((int16_t)o->ctype + tr);
            c->ctype = (uint16_t)(int16_t)((int16_t)c->ctype - tr);
            break;
        }
    }
    /* переcharge -> взрыв */
    if (c->life < 1000 && (int16_t)c->ctype >= 100)
        c->life = 1024;
    if (c->life == 1000) {
        int st = (int16_t)c->ctype;
        int carb = c->vy;
        c->life = 0;
        set_cell(x, y, PT_LAVA);
        cells[y][x].update_frame = frame_id;
        if (carb < 3) {
            int tt = 2268 + st * 100;
            temp_grid[y][x] = (int16_t)(tt > 30000 ? 30000 : tt);
            cells[y][x].ctype = PT_LITH; /* LITH -> LAVA(LITH) */
        } else {
            int tt = 17268 + st * 100;
            temp_grid[y][x] = (int16_t)(tt > 30000 ? 30000 : tt);
            cells[y][x].ctype = PT_GLAS; /* LITH -> LAVA(GLAS) */
        }
        return;
    }
    if (c->life > 0)
        c->life--; /* PROP_LIFE_DEC ядра эталона */
}

/* PLSM: конец жизни (эталон FIRE.cpp): ctype==NBLE -> NBLE,
 * биты H2|O2 -> WTRV(FIRE); иначе LIFE_KILL. Движение - газ. */
static void update_plsm(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mark_active(x, y);
    if (--c->life <= 0) {
        int16_t tp = temp_grid[y][x];
        if (c->ctype == PT_NBLE) {
            set_cell(x, y, PT_NBLE);
            temp_grid[y][x] = tp;
            cells[y][x].life = 0;
        } else if ((c->vx & 3) == 3) {
            set_cell(x, y, PT_WTRV);
            temp_grid[y][x] = tp;
            cells[y][x].life = 0;
            cells[y][x].ctype = PT_FIRE;
        } else {
            kill_cell(x, y);
            return;
        }
        cells[y][x].update_frame = frame_id;
        return;
    }
    update_gas(x, y);
}

/* GLAS: скачки давления разбивают стекло (эталон GLAS.cpp); укреплённое
 * стекло на холоде конденсирует LNTG. prev-press хранится в ctype. */
static void update_glas(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int press = pv_at(x, y) * 64 / 10;
    int strength = c->life / 120 + 16;
    int prev = (int16_t)c->ctype;
    if (strength < 16)
        strength = 16;
    /* при первой встрече prev=0 даст ложное срабатывание только при сильном pv: ок */
    if (press - prev > strength || press - prev < -strength) {
        int16_t tp = temp_grid[y][x];
        set_cell(x, y, PT_BGLA);
        temp_grid[y][x] = tp;
        cells[y][x].update_frame = frame_id;
        return;
    }
    c->ctype = (uint16_t)(int16_t)press;
    if (strength > 200 && temp_grid[y][x] < -1960 && pv_at(x, y) > 50 &&
        rng_chance(1, 100)) {
        /* эталон: укреплённое стекло на холоде собирает LNTG */
        static const int8_t cd4[4][2] = { {1,0},{-1,0},{0,1},{0,-1} };
        int k = (int)(rng_next() % 4u);
        int nx = x + cd4[k][0], ny = y + cd4[k][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE) {
            set_cell(nx, ny, PT_LNTG);
            cells[ny][nx].update_frame = frame_id;
            pv_add_at(x, y, -10);
            temp_grid[y][x] = (int16_t)(temp_grid[y][x] + 2000 > 30000 ? 30000 : temp_grid[y][x] + 2000);
        }
    }
}

/* QRTZ/PQRT: кристалл (эталон QRTZ.cpp). Заряд роста - в vx (-1 = мёртв).
 * Давление разбивает QRTZ в PQRT; SLTW заряжает; рост в пустые клетки. */
static void update_qrtz(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mat_id_t self = (mat_id_t)c->type;
    int dx, dy, press;
    if (c->life > 5)
        c->life = 5;
    else if (c->life > 0)
        c->life--; /* таймер после разрушения */
    mark_active(x, y);
    if (self == PT_QRTZ) {
        int tempK10 = temp_grid[y][x] + 2731; /* 0.1K */
        int tol = tempK10 * 10666 / 10000 / 10; /* tempK * 1.0666 */
        press = pv_at(x, y) * 64 / 10;
        if (press - (int16_t)c->ctype > tol || press - (int16_t)c->ctype < -tol) {
            int16_t tp = temp_grid[y][x];
            set_cell(x, y, PT_PQRT);
            temp_grid[y][x] = tp;
            cells[y][x].life = 5;
            cells[y][x].ctype = (uint16_t)(int16_t)press;
            cells[y][x].update_frame = frame_id;
            return;
        }
        c->ctype = (uint16_t)(int16_t)press;
    }
    /* поглощение SLTW заряжает кристалл */
    if (c->vx != -1) {
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && in_bounds(nx, ny) &&
                    (mat_id_t)cells[ny][nx].type == PT_SLTW && rng_chance(1, 500)) {
                    kill_cell(nx, ny);
                    c = &cells[y][x];
                    if (c->vx < 120)
                        c->vx++;
                }
            }
    }
    /* рост и диффузия заряда */
    if (c->vx > 0 && c->life <= 0) {
        int tries, grew = 0;
        for (tries = 0; tries < 9 && !grew; tries++) {
            int sx = (int)(rng_next() % 3u) - 1, sy = (int)(rng_next() % 3u) - 1;
            int nx, ny;
            if (!sx && !sy)
                continue;
            nx = x + sx; ny = y + sy;
            if (!in_bounds(nx, ny))
                continue;
            if ((mat_id_t)cells[ny][nx].type == PT_NONE) {
                set_cell(nx, ny, PT_QRTZ);
                temp_grid[ny][nx] = temp_grid[y][x];
                cells[ny][nx].vx = rng_chance(1, 2) ? -1 : 0; /* половина - мёртвый кварц */
                cells[ny][nx].update_frame = frame_id;
                c = &cells[y][x];
                c->vx--;
                if (self == PT_PQRT) {
                    int16_t tp = temp_grid[y][x];
                    set_cell(x, y, PT_QRTZ);
                    temp_grid[y][x] = tp;
                    cells[y][x].vx = c->vx;
                    cells[y][x].life = c->life;
                    cells[y][x].update_frame = frame_id;
                    c = &cells[y][x];
                    self = PT_QRTZ;
                }
                if (c->vx == 0 && rng_chance(1, 15))
                    c->vx = -1;
                grew = 1;
            }
        }
        if (!grew) {
            /* диффузия: отдать заряд соседнему кристаллу с меньшим зарядом */
            int rx = (int)(rng_next() % 5u) - 2, ry = (int)(rng_next() % 5u) - 2;
            int nx = x + rx, ny = y + ry;
            if ((rx || ry) && in_bounds(nx, ny)) {
                sim_cell_t *o = &cells[ny][nx];
                mat_id_t ot = (mat_id_t)o->type;
                if ((ot == PT_QRTZ || ot == PT_PQRT) && o->vx >= 0 && c->vx > o->vx) {
                    int diff = c->vx - o->vx;
                    if (diff == 1) { o->vx++; c->vx--; }
                    else { o->vx = (int8_t)(o->vx + diff / 2); c->vx = (int8_t)(c->vx - diff / 2); }
                }
            }
        }
    }
}

/* SLCN: ловит искру на расстоянии 4 по осям, только если холодный (эталон) */
static void update_slcn(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    static const int cx4[4] = { -4, 4, 0, 0 }, cy4[4] = { 0, 0, -4, 4 };
    int j;
    if (c->life != 0 || temp_grid[y][x] >= 1000)
        return;
    for (j = 0; j < 4; j++) {
        int nx = x + cx4[j], ny = y + cy4[j];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_SPRK &&
            cells[ny][nx].life > 0 && cells[ny][nx].life < 4) {
            int16_t tp = temp_grid[y][x];
            set_cell(x, y, PT_SPRK);
            cells[y][x].life = 4;
            cells[y][x].ctype = PT_SLCN;
            temp_grid[y][x] = tp;
            cells[y][x].update_frame = frame_id;
            return;
        }
    }
}

/* TUNG: кислород взрывает раскалённый вольфрам; шок давления -> BRMT(TUNG).
 * prev-press хранится в life. */
static void update_tung(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int tp = temp_grid[y][x], dx, dy, splode = 0;
    int hi_temp = mat_high_temp[PT_TUNG];
    mark_active(x, y);
    if (tp > 21270) { /* 2400K */
        for (dy = -1; dy <= 1 && !splode; dy++)
            for (dx = -1; dx <= 1 && !splode; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && in_bounds(nx, ny) &&
                    (mat_id_t)cells[ny][nx].type == PT_O2)
                    splode = 1;
            }
    }
    if ((tp > hi_temp && rng_chance(1, 20)) || splode) {
        if (rng_chance(1, 50)) {
            pv_add_at(x, y, 500);
        } else if (rng_chance(1, 100)) {
            set_cell(x, y, PT_FIRE);
            cells[y][x].life = (int16_t)(rng_next() % 500u);
            cells[y][x].update_frame = frame_id;
            return;
        } else {
            set_cell(x, y, PT_LAVA);
            cells[y][x].ctype = PT_TUNG;
            temp_grid[y][x] = (int16_t)tp;
            cells[y][x].update_frame = frame_id;
            return;
        }
        if (splode) {
            int nt2 = hi_temp + (200 + (int)(rng_next() % 600u)) * 10;
            temp_grid[y][x] = (int16_t)(nt2 > 30000 ? 30000 : nt2);
        }
        return;
    }
    {
        int press = pv_at(x, y) * 64 / 10;
        int prev = c->life;
        if (press - prev > 32 || press - prev < -32) {
            set_cell(x, y, PT_BRMT);
            cells[y][x].ctype = PT_TUNG;
            temp_grid[y][x] = (int16_t)tp;
            cells[y][x].update_frame = frame_id;
            return;
        }
        c->life = (int16_t)press;
    }
}

/* AMTR: антиматерия аннигилирует соседей (эталон AMTR.cpp) */
static void update_amtr(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy;
    mark_active(x, y);
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_NONE || t == PT_AMTR || t == PT_DMND || t == PT_CLNE ||
                t == PT_PCLN || t == PT_VOID || t == PT_BHOL || t == PT_NBHL ||
                t == PT_PRTI || t == PT_PRTO)
                continue;
            c = &cells[y][x];
            c->life++;
            if (c->life >= 4) {
                kill_cell(x, y);
                return;
            }
            if (rng_chance(1, 10)) {
                int16_t tp = temp_grid[ny][nx];
                set_cell(nx, ny, PT_PHOT);
                temp_grid[ny][nx] = tp;
                cells[ny][nx].update_frame = frame_id;
            } else {
                kill_cell(nx, ny);
            }
            pv_add_at(x, y, -20);
            if ((mat_id_t)cells[y][x].type != PT_AMTR)
                return;
        }
    }
    if ((mat_id_t)cells[y][x].type == PT_AMTR)
        update_gas(x, y);
}

/* DEST: разрушитель (эталон DEST.cpp): случайный сосед в r2 каждый кадр */
static void update_dest(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int rx = (int)(rng_next() % 5u) - 2, ry = (int)(rng_next() % 5u) - 2;
    int nx = x + rx, ny = y + ry;
    mat_id_t t;
    mark_active(x, y);
    if (!in_bounds(nx, ny))
        return;
    t = (mat_id_t)cells[ny][nx].type;
    if (t == PT_NONE || t == PT_DEST || t == PT_DMND || t == PT_BCLN ||
        t == PT_CLNE || t == PT_PCLN || t == PT_PBCN)
        return;
    if (c->life <= 0 || c->life > 37) {
        c->life = (int16_t)(30 + (int)(rng_next() % 20u));
        pv_add_at(x, y, 600);
    }
    if (t == PT_PLUT || t == PT_DEUT) {
        pv_add_at(x, y, 200);
        if (rng_chance(1, 2)) {
            /* эталон: DEST + PLUT/DEUT -> DEST + NEUT */
            set_cell(nx, ny, PT_NEUT);
            temp_grid[ny][nx] = 30000;
            cells[ny][nx].update_frame = frame_id;
            pv_add_at(x, y, 100);
            c->life -= 4;
        }
    } else if (t == PT_INSL) {
        set_cell(nx, ny, PT_PLSM); /* эталон: DEST + INSL -> DEST + PLSM */
        cells[ny][nx].update_frame = frame_id;
    } else if (rng_chance(1, 3)) {
        kill_cell(nx, ny);
        c->life -= 4 * (((unsigned)t < (unsigned)PT_MAT_COUNT &&
                          mat_table[t].state == MAT_STATE_SOLID) ? 3 : 1);
        if (c->life <= 0)
            c->life = 1;
    } else if ((unsigned)t >= (unsigned)PT_MAT_COUNT || mat_heat_conduct[t] != 0) {
        temp_grid[ny][nx] = 30000; /* эталон: раскалить соседа (не изолятор) */
    }
    temp_grid[y][x] = 30000;
    pv_add_at(x, y, 800);
    if ((mat_id_t)cells[y][x].type == PT_DEST)
        update_sand(x, y);
}

/* DMG: обломок взрывается при контакте (эталон DMG.cpp) */
static void update_dmg(int x, int y)
{
    int dx, dy, trig = 0;
    mark_active(x, y);
    for (dy = -1; dy <= 1 && !trig; dy++)
        for (dx = -1; dx <= 1 && !trig; dx++) {
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(x + dx, y + dy))
                continue;
            t = (mat_id_t)cells[y + dy][x + dx].type;
            if (t != PT_NONE && t != PT_DMG && t != PT_EMBR && t != PT_DMND &&
                t != PT_CLNE && t != PT_PCLN && t != PT_BCLN)
                trig = 1;
        }
    if (trig) {
        int rad = 25, ox, oy;
        kill_cell(x, y);
        for (oy = -rad; oy <= rad; oy++) {
            for (ox = -rad; ox <= rad; ox++) {
                int nx = x + ox, ny = y + oy;
                sim_cell_t *o;
                mat_id_t t;
                int d2, dist, fx, fy;
                if (!in_bounds(nx, ny))
                    continue;
                d2 = ox * ox + oy * oy;
                if (d2 > rad * rad)
                    continue;
                o = &cells[ny][nx];
                t = (mat_id_t)o->type;
                if (t == PT_NONE)
                    continue;
                dist = (int)sqrt((double)d2);
                if (dist < 1)
                    dist = 1;
                fx = ox * 7 / dist;
                fy = oy * 7 / dist;
                { int nvx = o->vx + fx; if (nvx > 127) nvx = 127; if (nvx < -127) nvx = -127; o->vx = (int8_t)nvx; }
                { int nvy = o->vy + fy; if (nvy > 127) nvy = 127; if (nvy < -127) nvy = -127; o->vy = (int8_t)nvy; }
                pv_add_at(nx, ny, 10);
                switch (t) {
                case PT_BMTL: set_cell(nx, ny, PT_BRMT); break;   /* DMG + BMTL -> BRMT */
                case PT_GLAS: set_cell(nx, ny, PT_BGLA); break;   /* DMG + GLAS -> BGLA */
                case PT_COAL: set_cell(nx, ny, PT_BCOL); break;   /* DMG + COAL -> BCOL */
                case PT_QRTZ: set_cell(nx, ny, PT_PQRT); break;   /* DMG + QRTZ -> PQRT */
                case PT_TUNG: {                                   /* DMG + TUNG -> BRMT(TUNG) */
                    int16_t tp = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_BRMT);
                    cells[ny][nx].ctype = PT_TUNG;
                    temp_grid[ny][nx] = tp;
                    break; }
                case PT_WOOD: set_cell(nx, ny, PT_SAWD); break;   /* DMG + WOOD -> SAWD */
                default: break;
                }
                if ((mat_id_t)cells[ny][nx].type != t)
                    cells[ny][nx].update_frame = frame_id;
            }
        }
        return;
    }
    update_sand(x, y);
}

/* LIGH: сегмент молнии (эталон LIGH.cpp): поджигает и раскаляет в r2, затухает */
static void update_ligh(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int tp = temp_grid[y][x];
    int heat = tp / 8 + 100;
    int dx, dy;
    mark_active(x, y);
    if (heat > 4000)
        heat = 4000;
    if (heat < 100)
        heat = 100;
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            if (t == PT_NONE || t == PT_LIGH || t == PT_TESC)
                continue;
            /* эталон: LIGH + горючее -> FIRE */
            if ((unsigned)t < (unsigned)PT_MAT_COUNT && mat_flammable[t] > 0 &&
                !(t == PT_SPNG && o->life != 0) &&
                rng_chance(mat_flammable[t] + pv_at(nx, ny), 1000)) {
                set_cell(nx, ny, PT_FIRE);
                cells[ny][nx].life = (int16_t)(180 + (int)(rng_next() % 80u));
                pv_add_at(x, y, 25);
                continue;
            }
            switch (t) {
            case PT_CLNE: case PT_THDR: case PT_DMND: case PT_FIRE: case PT_HEAC: {
                int nt2 = temp_grid[ny][nx] + heat / 10;
                if (nt2 > 30000) nt2 = 30000;
                temp_grid[ny][nx] = (int16_t)nt2;
                if (t == PT_HEAC && nt2 > mat_high_temp[PT_HEAC]) {
                    /* эталон: LIGH + HEAC перегретый -> LAVA(HEAC) */
                    set_cell(nx, ny, PT_LAVA);
                    cells[ny][nx].ctype = PT_HEAC;
                    temp_grid[ny][nx] = (int16_t)nt2;
                    cells[ny][nx].update_frame = frame_id;
                }
                break; }
            case PT_DEUT: case PT_PLUT: {
                int nt2 = temp_grid[ny][nx] + heat;
                if (nt2 > 30000) nt2 = 30000;
                temp_grid[ny][nx] = (int16_t)nt2;
                pv_add_at(x, y, heat / 4);
                if (rng_chance(1, 3)) {
                    /* эталон: LIGH + DEUT/PLUT -> LIGH + NEUT */
                    set_cell(nx, ny, PT_NEUT);
                    temp_grid[ny][nx] = (int16_t)nt2;
                    cells[ny][nx].update_frame = frame_id;
                }
                break; }
            case PT_COAL: case PT_BCOL:
                if (o->life > 100)
                    o->life = 99;
                break;
            case PT_STKM: case PT_STKM2:
                o->life = (int16_t)(o->life - heat / 100);
                break;
            default:
                break;
            }
        }
    }
    c = &cells[y][x];
    if ((mat_id_t)c->type == PT_LIGH) {
        if (c->life == 0)
            c->life = 8; /* эталон: сегмент живёт несколько кадров */
        if (--c->life <= 0)
            kill_cell(x, y);
    }
}

/* ANAR: у холодного пламени превращается в CFLM (эталон ANAR.cpp) */
static void update_anar(int x, int y)
{
    int dx, dy;
    mark_active(x, y);
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if ((dx || dy) && in_bounds(nx, ny) &&
                (mat_id_t)cells[ny][nx].type == PT_CFLM && rng_chance(1, 4)) {
                set_cell(x, y, PT_CFLM);
                cells[y][x].life = (int16_t)(50 + (int)(rng_next() % 150u));
                temp_grid[y][x] = -2730;
                temp_grid[ny][nx] = -2730;
                cells[y][x].update_frame = frame_id;
                pv_add_at(x, y, -5);
                return;
            }
        }
    if ((unsigned)PT_ANAR < (unsigned)PT_MAT_COUNT) {
        int st = mat_table[PT_ANAR].state;
        if (st == MAT_STATE_LIQUID)
            update_water(x, y);
        else if (st == MAT_STATE_POWDER)
            update_sand(x, y);
        else if (st == MAT_STATE_GAS)
            update_gas(x, y);
    }
}

static void update_gas_element(int x, int y)
{
    if (pv_at(x, y) > 60 && rng_chance(1, 20)) { /* эталон: GAS -> OIL при pv>6.0 */
        set_cell(x, y, PT_OIL);
        cells[y][x].update_frame = frame_id;
        return;
    }
    /* GAS в эталоне Flammable=600: у огня вспыхивает почти сразу. */
    if (neighbor_is_heat(x, y)) {
        mark_active(x, y);
        if (rng_chance(4, 5)) {
            set_cell(x, y, PT_FIRE);
            cells[y][x].update_frame = frame_id;
            return;
        }
    }
    update_gas(x, y);
}

static void deut_explode(int x, int y)
{
    /* Эталон DeutExplosion: концентрация (life) -> пачка нейтронов.
     * Масштаб наш: 1 + life/12, потолок 9 (в эталоне life/50 до 340). */
    sim_cell_t *cell = &cells[y][x];
    int n = 1 + (cell->life > 0 ? cell->life / 12 : 0);
    int dx, dy;
    if (n > 9)
        n = 9;
    { int pvnow = pv_grid[y >> 2][x >> 2] + 60 * n;
      pv_grid[y >> 2][x >> 2] = (int16_t)(pvnow > 3000 ? 3000 : pvnow); pv_mark(y); }
    set_cell(x, y, PT_NEUT);
    cells[y][x].update_frame = frame_id;
    for (dy = -1; dy <= 1 && n > 1; dy++) {
        for (dx = -1; dx <= 1 && n > 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if ((dx || dy) && in_bounds(nx, ny) &&
                (mat_id_t)cells[ny][nx].type == PT_NONE) {
                set_cell(nx, ny, PT_NEUT);
                cells[ny][nx].update_frame = frame_id;
                n--;
            }
        }
    }
    mark_active(x, y);
}

static void update_deut(int x, int y)
{
    /* DEUT: жидкость; концентрация (life) растёт поглощением соседей
     * до room-temp предела эталона (~33 без температурного поля). */
    sim_cell_t *cell = &cells[y][x];
    int tp = temp_grid[y][x];
    const int maxlife = tp <= 0 ? 200 : (tp <= 500 ? 33 : 10); /* холод концентрирует */
    int dx, dy;
    if (cell->life < maxlife) {
        for (dy = -1; dy <= 1 && cell->life < maxlife; dy++) {
            for (dx = -1; dx <= 1 && cell->life < maxlife; dx++) {
                int nx, ny;
                sim_cell_t *nb;
                if (!(dx || dy))
                    continue;
                nx = x + dx;
                ny = y + dy;
                if (!in_bounds(nx, ny))
                    continue;
                nb = &cells[ny][nx];
                if ((mat_id_t)nb->type == PT_DEUT && rng_chance(1, 3) &&
                    nb->life <= maxlife - cell->life - 1) {
                    cell->life = (int16_t)(cell->life + nb->life + 1);
                    kill_cell(nx, ny);
                }
            }
        }
    }
    update_water(x, y);
}

/* --- взрывчатка --- */

static int explosion_power(mat_id_t t)
{
    switch (t) {
    case PT_GUNP: return 10;
    case PT_NITR: return 13;
    case PT_CLST: return 17;
    case PT_FWRK: return 8;
    case PT_PLUT: return 18;
    case PT_PLEX: return 16; /* C-4 */
    case PT_C5:   return 14;
    case PT_FIRW: return 7;
    case PT_RBDM: return 14;
    case PT_LRBD: return 12;
    default:      return 22; /* PT_BANG (TNT) и прочие */
    }
}

static int fuse_delay(mat_id_t t)
{
    switch (t) {
    case PT_GUNP: return 3 + (int)(rng_next() % 3u);
    case PT_NITR: return 2 + (int)(rng_next() % 2u);
    case PT_CLST: return 4 + (int)(rng_next() % 5u);
    case PT_FWRK: return 6 + (int)(rng_next() % 6u);
    default:      return 6 + (int)(rng_next() % 7u); /* PT_BANG */
    }
}

static void ignite_cell(int x, int y, int delay)
{
    sim_cell_t *c = &cells[y][x];
    if (is_explosive_type((mat_id_t)c->type) && c->life == 0) {
        c->life = (int16_t)delay;
        mark_active(x, y);
    }
}

static void explode_at(int cx, int cy, int power)
{
    int R = power, dx, dy;
    for (dy = -R; dy <= R; dy++) {
        for (dx = -R; dx <= R; dx++) {
            int nx = cx + dx, ny = cy + dy;
            int d2 = dx * dx + dy * dy;
            sim_cell_t *c;
            mat_id_t t;
            float f;
            if (d2 > R * R || !in_bounds(nx, ny))
                continue;
            c = &cells[ny][nx];
            t = (mat_id_t)c->type;
            if (is_wall(t))
                continue;
            f = 1.0f - sqrtf((float)d2) / (float)R;
            if (t == PT_NONE) {
                /* ударная волна поджигает воздух у края взрыва */
                if (f < 0.45f && rng_chance(1, 6))
                    set_cell(nx, ny, PT_FIRE);
                continue;
            }
            if (is_conductor_type(t)) { /* металлы держатся до самого центра */
                if (f > 0.8f && rng_chance(1, 3))
                    kill_cell(nx, ny);
                continue;
            }
            if (t == PT_GLAS) { /* стекло крошится от ударной волны */
                kill_cell(nx, ny);
                continue;
            }
            if (is_explosive_type(t) && (nx != cx || ny != cy)) {
                ignite_cell(nx, ny, 1 + (int)(rng_next() % 4u)); /* цепная реакция */
                continue;
            }
            if (t == PT_WOOD || t == PT_COAL || t == PT_WAX) {
                if (rng_chance((int)(f * 100.0f), 100))
                    set_cell(nx, ny, PT_FIRE);
                else if (f > 0.5f)
                    kill_cell(nx, ny);
                continue;
            }
            if (t == PT_ICEI) {
                set_cell(nx, ny, PT_WATR);
                continue;
            }
            if ((int)(rng_next() % 1000u) < (int)(f * 900.0f))
                kill_cell(nx, ny);
            else if ((nx != cx || ny != cy) && rng_chance(1, 5))
                set_cell(nx, ny, PT_FIRE);
        }
    }
    { int pvnow = pv_grid[cy >> 2][cx >> 2] + 300; /* всплеск давления: +30.0 */
      pv_grid[cy >> 2][cx >> 2] = (int16_t)(pvnow > 3000 ? 3000 : pvnow); pv_mark(cy); }
    kill_cell(cx, cy); /* эпицентр всегда выгорает */
}

/* v32: полноценное ружьё. Если сгоревший фитиль - порох в патроннике
 * со стволом (пустой канал >=28 клеток, фланги твёрдые), это выстрел:
 * связный порох камеры сгорает, пуля-нейтрон уходит на полной скорости,
 * вспышка и импульс давления в канале. Свободный порох взрывается как раньше. */
static int gun_try_fire(int x, int y)
{
    static const int8_t gdirs[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
    int di;
    for (di = 0; di < 4; di++) {
        int dx = gdirs[di][0], dy = gdirs[di][1];
        int px = -dy, py = dx;
        int k, none_cells = 0, first_none = -1, fx = -1, fy = -1;
        int flank_ok = 0, flank_tot = 0;
        for (k = 1; k <= 56; k++) {
            int cx = x + dx * k, cy = y + dy * k;
            mat_id_t t;
            if (!in_bounds(cx, cy))
                break;
            t = (mat_id_t)cells[cy][cx].type;
            if (t == PT_GUNP)
                continue;
            if (t != PT_NONE)
                break;
            if (first_none < 0) { first_none = k; fx = cx; fy = cy; }
            none_cells++;
            if (k >= 2 && k <= 24) {
                int s1ok = 0, s2ok = 0, si;
                flank_tot++;
                for (si = 0; si < 2; si++) {
                    int sg = si ? -1 : 1;
                    int ax = cx + sg * px, ay = cy + sg * py;
                    int bx2 = cx + 2 * sg * px, by2 = cy + 2 * sg * py;
                    mat_id_t fa = in_bounds(ax, ay) ? (mat_id_t)cells[ay][ax].type : PT_NONE;
                    mat_id_t fb = in_bounds(bx2, by2) ? (mat_id_t)cells[by2][bx2].type : PT_NONE;
                    int ok = 0;
                    if (fa != PT_NONE && fa != PT_H2 && fa != PT_O2 && fa != PT_GAS &&
                        fa != PT_WTRV && fa != PT_SMKE && fa != PT_FIRE && fa != PT_CO2)
                        ok = 1; /* фланк твёрдый сам (или порох патронника) */
                    else if (fa == PT_NONE && fb != PT_NONE && fb != PT_H2 &&
                             fb != PT_O2 && fb != PT_GAS && fb != PT_WTRV &&
                             fb != PT_SMKE && fb != PT_FIRE && fb != PT_CO2)
                        ok = 1; /* канал в 2 клетки: стена за второй клеткой */
                    if (si) s2ok = ok; else s1ok = ok;
                }
                if (s1ok && s2ok)
                    flank_ok++;
            }
        }
        if (none_cells < 28 || first_none < 0 || first_none > 14 ||
            flank_tot == 0 || flank_ok * 4 < flank_tot * 3)
            continue;
        /* выстрел! съедаем весь связный порох патронника */
        { int16_t stack_x[1024], stack_y[1024];
          int sp = 0;
          static const int8_t d4[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
          kill_cell(x, y);
          stack_x[sp] = (int16_t)x; stack_y[sp] = (int16_t)y; sp++;
          while (sp > 0) {
              int cx, cy, j;
              sp--; cx = stack_x[sp]; cy = stack_y[sp];
              for (j = 0; j < 4; j++) {
                  int nx = cx + d4[j][0], ny = cy + d4[j][1];
                  if (in_bounds(nx, ny) &&
                      (mat_id_t)cells[ny][nx].type == PT_GUNP && sp < 1024) {
                      kill_cell(nx, ny);
                      stack_x[sp] = (int16_t)nx; stack_y[sp] = (int16_t)ny; sp++;
                  }
              }
          } }
        /* пуля по стволу */
        { int bx = x, by = y, k2;
          for (k2 = 1; k2 <= 20; k2++) {
              int cx = x + dx * k2, cy = y + dy * k2;
              if (!in_bounds(cx, cy))
                  break;
              if ((mat_id_t)cells[cy][cx].type == PT_NONE) { bx = cx; by = cy; break; }
          }
          if (in_bounds(bx, by) && (mat_id_t)cells[by][bx].type == PT_NONE) {
              set_cell(bx, by, PT_NEUT);
              cells[by][bx].vx = (int8_t)(dx * 118);
              cells[by][bx].vy = (int8_t)(dy * 118);
              cells[by][bx].life = 400;
              cells[by][bx].update_frame = frame_id;
              mark_active(bx, by);
          } }
        /* вспышка в канале, давление выстрела, дым у дула */
        { int k2;
          for (k2 = 0; k2 < 3; k2++) {
              int cx = fx + dx * k2, cy = fy + dy * k2;
              if (in_bounds(cx, cy) && (mat_id_t)cells[cy][cx].type == PT_NONE) {
                  set_cell(cx, cy, PT_FIRE);
                  cells[cy][cx].vx = 0;
                  cells[cy][cx].update_frame = frame_id;
              }
              if (in_bounds(cx, cy))
                  pv_add_at(cx, cy, 45);
          }
          for (k2 = 3; k2 < 9; k2++) {
              int cx = fx + dx * k2, cy = fy + dy * k2;
              if (in_bounds(cx, cy) &&
                  (mat_id_t)cells[cy][cx].type == PT_NONE && rng_chance(1, 2)) {
                  set_cell(cx, cy, PT_SMKE);
                  cells[cy][cx].update_frame = frame_id;
              }
          } }
        pv_add_at(x, y, 160); /* отдача давлением в казённик */
        return 1;
    }
    return 0;
}

static void update_explosive(int x, int y)
{
    sim_cell_t *cell = &cells[y][x];
    mat_id_t t = (mat_id_t)cell->type;
    if (t == PT_C5) {
        /* эталон C5.update: соседи холоднее 100K (или CFLM) с шансом 1/6
         * превращают C5 в холодное пламя CFLM при температуре 0K */
        int dx, dy;
        for (dy = -2; dy <= 2; dy++) {
            for (dx = -2; dx <= 2; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                int npv;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                if (nt == PT_NONE || nt == PT_C5)
                    continue;
                if ((nt == PT_CFLM ||
                     ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
                      mat_heat_conduct[nt] > 0 && temp_grid[ny][nx] < -1730)) &&
                    rng_chance(1, 6)) {
                    set_cell(x, y, PT_CFLM);
                    cells[y][x].life = (int16_t)(50 + (int)(rng_next() % 150u));
                    npv = pv_at(x, y) + 15;
                    pv_grid[y >> 2][x >> 2] = (int16_t)(npv > 3000 ? 3000 : npv);
                    pv_mark(y);
                    return;
                }
            }
        }
    }
    if (t == PT_CLST) {
        /* эталон CLST.cpp: WATR 1/1500 -> PSTS; NITR -> 2xBANG */
        int dx, dy;
        for (dy = -2; dy <= 2; dy++) {
            for (dx = -2; dx <= 2; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                if (nt == PT_WATR && rng_chance(1, 1500)) {
                    set_cell(x, y, PT_PSTS);
                    cells[y][x].update_frame = frame_id;
                    kill_cell(nx, ny);
                    return;
                } else if (nt == PT_NITR) {
                    set_cell(nx, ny, PT_BANG);
                    cells[ny][nx].update_frame = frame_id;
                    set_cell(x, y, PT_BANG);
                    cells[y][x].update_frame = frame_id;
                    return;
                }
            }
        }
    }
    if (cell->life > 0) { /* фитиль горит */
        mark_active(x, y); /* не спать: реакция возможна в любой кадр */ /* тайл не спит, пока горит фитиль */
        if (--cell->life == 0) {
            if (t == PT_GUNP && gun_try_fire(x, y))
                return; /* v32: выстрел из ствола вместо взрыва пороха */
            explode_at(x, y, explosion_power(t));
        }
        return;
    }
    if (neighbor_is_heat(x, y)) {
        ignite_cell(x, y, fuse_delay(t));
        return;
    }
    if (is_powder_type(t))
        update_sand(x, y);
    else if (is_liquid_type(t))
        update_water(x, y);
    /* PT_BANG (TNT) - твёрдый блок, просто лежит */
}

/* --- порошки --- */

static void update_snow(int x, int y)
{
    /* эталон SNOW: FRZW-ctype самоохлаждается; SALT/SLTW -> 2xSLTW;
     * таяние - по табличному температурному переходу (273.15K -> WATR) */
    sim_cell_t *c = &cells[y][x];
    int dx, dy;
    if (c->ctype == PT_FRZW && temp_grid[y][x] > -2720) {
        temp_grid[y][x] -= 10;
        mark_active(x, y);
    }
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_SALT || t == PT_SLTW) {
                mark_active(x, y);
                if (rng_chance(1, 333)) {
                    set_cell(nx, ny, PT_SLTW);
                    cells[ny][nx].update_frame = frame_id;
                    set_cell(x, y, PT_SLTW);
                    cells[y][x].update_frame = frame_id;
                    return;
                }
            }
        }
    }
    if (neighbor_is_heat(x, y))
        mark_active(x, y); /* не спать у тепла */
    update_sand(x, y);
}

static void update_salt(int x, int y)
{
    /* Эталон WATR.update: вода рядом с солью с шансом 1/50 становится солёной,
     * а сама крупинка соли растворяется лишь с шансом 1/3 от этого случая -
     * растворение занимает секунды, а не один кадр. */
    if (neighbor_is_type(x, y, PT_WATR)) {
        mark_active(x, y); /* не спать: реакция возможна в любой кадр */
        if (rng_chance(1, 50)) {
            int dx, dy, done = 0;
            for (dy = -1; dy <= 1 && !done; dy++)
                for (dx = -1; dx <= 1 && !done; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if ((dx || dy) && in_bounds(nx, ny) &&
                        (mat_id_t)cells[ny][nx].type == PT_WATR) {
                        set_cell(nx, ny, PT_SLTW);
                        cells[ny][nx].update_frame = frame_id;
                        done = 1;
                    }
                }
            if (done && rng_chance(1, 3)) {
                set_cell(x, y, PT_SLTW);
                cells[y][x].update_frame = frame_id;
                return;
            }
        }
    }
    update_sand(x, y);
}

static void update_dust(int x, int y)
{
    if (neighbor_is_heat(x, y)) {
        mark_active(x, y); /* пыль у огня может вспыхнуть в любой кадр */
        if (rng_chance(1, 3)) {
            set_cell(x, y, PT_FIRE);
            cells[y][x].update_frame = frame_id;
            return;
        }
    }
    update_sand(x, y);
    if ((mat_id_t)cells[y][x].type == PT_DUST && rng_chance(1, 5))
        try_move(x, y, x + dir_coin(x, y), y); /* лёгкая пыль сносится вбок */
}

/* --- жидкости v2 --- */

static void update_oil(int x, int y)
{
    if (((frame_id + (uint32_t)x * 31u + (uint32_t)y * 17u) % 3u) != 0)
        return; /* вязкость: масло течёт втрое медленнее воды */
    if (neighbor_is_heat(x, y))
        mark_active(x, y); /* не спать у тепла: OIL -> GAS по таблице, дальше горит газ */
    if (in_bounds(x, y - 1) && (mat_id_t)cells[y - 1][x].type == PT_WATR &&
        try_move(x, y, x, y - 1))
        return; /* масло всплывает сквозь воду */
    update_water(x, y);
}

/* --- Дым (PT_SMKE) - только под крышей и между стенами (просьба v24) --- */
static int smoke_blocker(int x, int y)
{
    mat_id_t t;
    if (!in_bounds(x, y))
        return 1;
    t = (mat_id_t)cells[y][x].type;
    if (t == PT_NONE)
        return 0;
    if ((unsigned)t < (unsigned)PT_MAT_COUNT && mat_table[t].state == MAT_STATE_GAS)
        return 0;
    return 1;
}
static int smoke_enclosed(int x, int y)
{
    int i, up = 0, lf = 0, rt = 0;
    for (i = 1; i <= 48 && !up; i++) if (smoke_blocker(x, y - i)) up = 1;
    for (i = 1; i <= 48 && !lf; i++) if (smoke_blocker(x - i, y)) lf = 1;
    for (i = 1; i <= 48 && !rt; i++) if (smoke_blocker(x + i, y)) rt = 1;
    return up && lf && rt;
}
static void spawn_smoke(int x, int y)
{
    if (smoke_enclosed(x, y))
        set_cell(x, y, PT_SMKE);
}

static void update_lava(int x, int y)
{
    int dx, dy;
    sim_cell_t *c = &cells[y][x];
    int pres = pv_at(x, y); /* наши pv = эталон*10 */
    /* --- химия по ctype (эталон FIRE.cpp) --- */
    if (c->ctype == PT_ROCK) {
        if (pres <= -90) {
            c->ctype = PT_STNE;
        } else if (pres >= 250 && rng_chance(1, 12500)) {
            if (pres <= 500) {
                c->ctype = rng_chance(1, 2) ? PT_BRMT : PT_CNCT;
            } else if (pres <= 750) {
                c->ctype = (pres >= 730 || rng_chance(1, 8)) ? PT_GOLD : PT_QRTZ;
            } else if (pres <= 1000 && temp_grid[y][x] >= 25000) {
                c->ctype = rng_chance(1, 5) ? PT_TTAN : PT_IRON;
            } else if (temp_grid[y][x] >= 25000 && rng_chance(1, 5)) {
                if (rng_chance(1, 5)) c->ctype = PT_URAN;
                else if (rng_chance(1, 5)) c->ctype = PT_PLUT;
                else c->ctype = PT_TUNG;
            }
        }
    } else if (c->ctype == PT_GOLD) {
        if (pres < -2000 && temp_grid[y][x] > 17680 && rng_chance(1, 20000)) {
            c->ctype = PT_PTNM; /* LAVA(GOLD) -> LAVA(PTNM) */
            pv_add_at(x, y, 20);
        }
    } else if (c->ctype == PT_STNE || c->ctype == PT_NONE) {
        if (pres >= 300 && (temp_grid[y][x] > 10250 || pres < 800))
            c->ctype = PT_ROCK; /* LAVA -> LAVA(ROCK) */
    }
    /* --- соседи в радиусе 2 --- */
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t nt;
            sim_cell_t *o;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            nt = (mat_id_t)o->type;
            c = &cells[y][x];
            if (nt == PT_COAL || nt == PT_BCOL) {
                if (c->ctype == PT_IRON && rng_chance(1, 500)) {
                    c->ctype = PT_METL; /* LAVA(IRON) + COAL/BCOL -> LAVA(METL) */
                    kill_cell(nx, ny);
                    continue;
                }
                if ((c->ctype == PT_STNE || c->ctype == PT_NONE) && rng_chance(1, 60)) {
                    c->ctype = PT_SLCN; /* LAVA + COAL/BCOL -> LAVA(SLCN) */
                    kill_cell(nx, ny);
                    continue;
                }
            }
            if (nt == PT_GLAS && c->ctype == PT_SALT && o->life < 28080)
                o->life++; /* LAVA(SALT) укрепляет GLAS */
            if (nt == PT_LAVA) {
                if (c->ctype == PT_QRTZ && o->ctype == PT_CLST) {
                    int need = pres > 0 ? pres : 0;
                    if (temp_grid[y][x] >= need + 22960) {
                        c->ctype = PT_CRMC; /* LAVA(QRTZ)+LAVA(CLST) -> 2xLAVA(CRMC) */
                        o->ctype = PT_CRMC;
                    }
                } else if (c->ctype == PT_SLCN &&
                           (o->ctype == PT_METL || o->ctype == PT_BMTL)) {
                    c->ctype = PT_NSCN; /* LAVA(SLCN)+LAVA(METL) -> NSCN+PSCN */
                    o->ctype = PT_PSCN;
                    c->vx = 0;
                } else if (c->ctype == PT_SLCN && o->ctype == PT_SALT) {
                    if (temp_grid[y][x] > 1805 && rng_chance(1, 1000)) {
                        c->ctype = PT_LITH; /* LAVA(SLCN)+LAVA(SALT) -> LAVA(LITH) */
                        c->vx = 0; c->vy = 0; c->life = 0;
                        kill_cell(nx, ny);
                        continue;
                    }
                } else if (c->ctype == PT_ROCK && o->ctype == PT_GOLD &&
                           o->vx == 0 && pres >= 500 && rng_chance(1, 10000)) {
                    c->ctype = PT_GOLD; /* жилы золота в породе */
                    if (dx > 1 || dx < -1) c->vx = 1;
                } else if (c->ctype == PT_HEAC && o->ctype == PT_HEAC &&
                           temp_grid[ny][nx] > 9727) {
                    int16_t tp = temp_grid[ny][nx];
                    set_cell(nx, ny, PT_LAVA);
                    temp_grid[ny][nx] = tp;
                    cells[ny][nx].ctype = PT_HEAC;
                    cells[ny][nx].update_frame = frame_id;
                }
            } else if (nt == PT_O2 && c->ctype == PT_SLCN) {
                /* LAVA(SLCN) + O2 -> LAVA(SAND/CLST/PQRT/STNE) */
                int r3 = (int)(rng_next() % 3u);
                if (r3 == 0) c->ctype = PT_SAND;
                else if (r3 == 1) c->ctype = (temp_grid[y][x] >= 25000) ? PT_PQRT : PT_CLST;
                else c->ctype = PT_STNE;
                c->vx = 0;
                kill_cell(nx, ny);
                continue;
            } else if (nt == PT_HEAC && c->ctype == PT_HEAC &&
                       temp_grid[ny][nx] > 9727) {
                int16_t tp = temp_grid[ny][nx];
                set_cell(nx, ny, PT_LAVA);
                temp_grid[ny][nx] = tp;
                cells[ny][nx].ctype = PT_HEAC;
                cells[ny][nx].update_frame = frame_id;
            }
        }
    }
    c = &cells[y][x];
    /* --- старая реакция с водой (каждый кадр) --- */
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            if ((mat_id_t)cells[ny][nx].type == PT_WATR || (mat_id_t)cells[ny][nx].type == PT_WTRV) {
                mark_active(x, y); /* не спать: реакция возможна в любой кадр */ /* рядом вода: реакция возможна в любой кадр */
                if (rng_chance(1, 3)) {
                    spawn_smoke(nx, ny); /* вода вскипает в дым - только в помещении */
                    if (rng_chance(1, 4)) {
                        set_cell(x, y, PT_STNE); /* лава остывает в камень */
                        cells[y][x].update_frame = frame_id;
                        return;
                    }
                }
            }
        }
    }
    if (((frame_id + (uint32_t)x * 31u + (uint32_t)y * 17u) % 4u) != 0)
        return; /* вязкость: лава течёт вчетверо медленнее воды (реакция выше - каждый кадр) */
    if (try_move(x, y, x, y + 1))
        return;
    {
        int dir = dir_coin(x, y);
        if (try_move(x, y, x + dir, y + 1))
            return;
        if (try_move(x, y, x - dir, y + 1))
            return;
        if (rng_chance(1, 2)) { /* лава течёт вбок вдвое медленнее воды */
            if (try_move(x, y, x + dir, y))
                return;
            try_move(x, y, x - dir, y);
        }
    }
}


/* Твёрдость для кислот/щелочей (эталон elements[].Hardness; выборочная таблица +
 *Fallback по состоянию: твёрдое 30, порошок 20, жидкость 10, газ 0). */
static int acid_hardness(mat_id_t t)
{
    switch (t) {
    case PT_METL: case PT_WIRE: return 50;
    case PT_IRON: return 45;
    case PT_GOLD: return 40;
    case PT_TTAN: return 60;
    case PT_PTNM: return 75;
    case PT_TUNG: return 80;
    case PT_BMTL: return 50;
    case PT_BRMT: return 60;
    case PT_GLAS: return 35;
    case PT_STNE: return 45;
    case PT_CRMC: return 70;
    case PT_LITH: return 30;
    case PT_SLCN: return 50;
    case PT_BREC: return 40;
    default:
        if ((unsigned)t >= (unsigned)PT_MAT_COUNT)
            return 30;
        { int st = mat_table[t].state;
          return st == MAT_STATE_SOLID ? 30 : st == MAT_STATE_POWDER ? 20
               : st == MAT_STATE_LIQUID ? 10 : 0; }
    }
}

/* GLAS защищает стоящее за ним от кислоты (эталон parts_avg; приближение: 3x3 вокруг цели) */
static int glas_protects(int tx, int ty)
{
    int dx, dy;
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++) {
            int nx = tx + dx, ny = ty + dy;
            if ((dx || dy) && in_bounds(nx, ny) &&
                (mat_id_t)cells[ny][nx].type == PT_GLAS)
                return 1;
        }
    return 0;
}

static void update_acid(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, trade;
    if (c->life <= 0)
        c->life = 75;
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_NONE || t == PT_ACID || t == PT_CAUS)
                continue;
            if (t == PT_PLEX || t == PT_NITR || t == PT_GUNP || t == PT_RBDM || t == PT_LRBD) {
                /* эталон: ACID + взрывчатка -> 2xFIRE */
                set_cell(x, y, PT_FIRE); cells[y][x].life = 4;
                set_cell(nx, ny, PT_FIRE); cells[ny][nx].life = 4;
                return;
            } else if (t == PT_WTRV) {
                if (rng_chance(1, 250)) {
                    /* эталон: ACID + WTRV -> CAUS */
                    set_cell(x, y, PT_CAUS);
                    cells[y][x].life = (int16_t)(25 + (int)(rng_next() % 50u));
                    kill_cell(nx, ny);
                    return;
                }
            } else if (t != PT_CLNE && t != PT_PCLN && t != PT_FOG && t != PT_RIME && !is_wall(t)) {
                if (c->life > 50) {
                    int h = acid_hardness(t);
                    if (h > 0 && rng_chance(h, 1000) && !glas_protects(nx, ny)) {
                        int nt2 = (60 - h) * 7;
                        if (nt2 < 0) nt2 = 0;
                        temp_grid[y][x] = (int16_t)(temp_grid[y][x] + nt2 > 30000 ? 30000 : temp_grid[y][x] + nt2);
                        c->life--;
                        if (t == PT_LITH)
                            set_cell(nx, ny, PT_H2); /* эталон: ACID + LITH -> H2 */
                        else
                            kill_cell(nx, ny);
                    }
                } else {
                    kill_cell(x, y); /* слабая кислота умирает от контакта */
                    return;
                }
            }
        }
    }
    /* диффузия жизни между клетками кислоты (эталон, 2 попытки) */
    for (trade = 0; trade < 2; trade++) {
        int nx = x + (int)(rng_next() % 5u) - 2, ny = y + (int)(rng_next() % 5u) - 2;
        sim_cell_t *o;
        int diff;
        if ((mat_id_t)cells[y][x].type != PT_ACID)
            return;
        if (!in_bounds(nx, ny) || (nx == x && ny == y))
            continue;
        o = &cells[ny][nx];
        if (o->type != PT_ACID)
            continue;
        c = &cells[y][x];
        if (c->life > o->life && c->life > 0) {
            diff = c->life - o->life;
            if (diff == 1) { o->life++; c->life--; }
            else { o->life = (int16_t)(o->life + diff / 2); c->life = (int16_t)(c->life - diff / 2); }
        }
    }
    if (((frame_id + (uint32_t)x * 31u + (uint32_t)y * 17u) % 2u) != 0)
        return; /* вязкость: кислота течёт вдвое медленнее воды */
    update_water(x, y);
}

static void update_base(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, trade, pres, skip_move = 0;
    if (c->life < 1) c->life = 1;
    if (c->life > 100) c->life = 100;
    mark_active(x, y);
    pres = pv_at(x, y);
    /* кипение: BASE -> BOYL или рост концентрации (эталон) */
    if (c->life < 100 && pres < 10 && temp_grid[y][x] > 1200) {
        if (rng_chance(1, 20)) {
            if (rng_chance(1, c->life + 1)) {
                set_cell(x, y, PT_BOYL);
                return;
            } else {
                c->life++;
                temp_grid[y][x] = (int16_t)(temp_grid[y][x] - 200 / c->life);
            }
        }
    }
    /* замерзание в ICEI(BASE): точка замерзания падает с концентрацией */
    if (temp_grid[y][x] < -(c->life * 5) / 2) {
        set_cell(x, y, PT_ICEI);
        cells[y][x].ctype = PT_BASE;
        cells[y][x].life = 0;
        return;
    }
    for (dy = -1; dy <= 1 && !skip_move; dy++) {
        for (dx = -1; dx <= 1 && !skip_move; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            if (t == PT_BASE || t == PT_SALT || t == PT_SLTW || t == PT_BOYL ||
                t == PT_MERC || t == PT_BMTL || t == PT_BRMT || t == PT_SOAP ||
                t == PT_CLNE || t == PT_PCLN || is_wall(t) ||
                ((t == PT_ICEI || t == PT_SNOW) && o->ctype == PT_BASE) ||
                (t == PT_SPRK && (o->ctype == PT_BMTL || o->ctype == PT_BRMT)))
                continue;
            if ((t == PT_WATR || t == PT_DSTW || t == PT_CBNW)) {
                /* эталон: BASE разбавляется водой */
                if (c->life > 1 && rng_chance(1, 20)) {
                    int sat = c->life / 2;
                    set_cell(nx, ny, PT_BASE);
                    cells[ny][nx].life = (int16_t)sat;
                    temp_grid[ny][nx] = (int16_t)(temp_grid[ny][nx] + sat);
                    c = &cells[y][x];
                    c->life = (int16_t)(c->life - sat);
                    mark_active(nx, ny);
                }
            } else if (t == PT_ACID) {
                /* эталон: BASE нейтрализует ACID -> SLTW */
                if (o->life > 50 && c->life > 0) { o->life--; c->life--; }
                if (o->life <= 50) {
                    set_cell(nx, ny, PT_SLTW);
                    cells[ny][nx].update_frame = frame_id;
                }
                if (c->life <= 0) {
                    set_cell(x, y, PT_SLTW);
                    cells[y][x].update_frame = frame_id;
                    skip_move = 1;
                }
            } else if (t == PT_CAUS) {
                /* эталон: BASE нейтрализует CAUS (CAUS умирает, BASE -> SLTW) */
                if (o->life > 50 && c->life > 0) { o->life--; c->life--; }
                if (o->life <= 50)
                    kill_cell(nx, ny);
                if (c->life <= 0) {
                    set_cell(x, y, PT_SLTW);
                    cells[y][x].update_frame = frame_id;
                    skip_move = 1;
                }
            } else if (t == PT_OIL) {
                /* эталон: BASE + OIL -> SOAP */
                if (c->life >= 70) {
                    set_cell(x, y, PT_SOAP);
                    cells[y][x].update_frame = frame_id;
                    kill_cell(nx, ny);
                    skip_move = 1;
                }
            } else if (t == PT_GOO) {
                if (c->life > 1) { /* эталон: BASE + GOO -> BASE + GEL */
                    set_cell(nx, ny, PT_GEL);
                    cells[ny][nx].update_frame = frame_id;
                    c->life--;
                }
            } else if (t == PT_BCOL) {
                if (c->life > 1) { /* эталон: BASE + BCOL -> BASE + GUNP */
                    set_cell(nx, ny, PT_GUNP);
                    cells[ny][nx].update_frame = frame_id;
                    c->life--;
                }
            } else if (t == PT_LAVA && o->ctype == PT_ROCK && pres >= 10 && rng_chance(1, 1000)) {
                /* эталон: BASE + LAVA(ROCK) при давлении -> MERC */
                set_cell(x, y, PT_MERC);
                cells[y][x].update_frame = frame_id;
                kill_cell(nx, ny);
                skip_move = 1;
            } else if (c->life >= 10 && (unsigned)t < (unsigned)PT_MAT_COUNT &&
                       (mat_flags[t] & MF_CONDUCTOR) && mat_table[t].state == MAT_STATE_SOLID &&
                       rng_chance(1, 10)) {
                /* эталон: BASE ржавит проводящие твёрдые в BMTL */
                set_cell(nx, ny, PT_BMTL);
                cells[ny][nx].life = (int16_t)(20 + (int)(rng_next() % 10u));
                cells[ny][nx].update_frame = frame_id;
                c->life--;
            } else {
                int h = acid_hardness(t);
                if (h > 0 && h < 50 && c->life >= 2 * h && rng_chance(50 - h, 1000)) {
                    /* эталон: BASE растворяет мягкое вещество */
                    kill_cell(nx, ny);
                    c->life = (int16_t)(c->life - 2);
                }
            }
            c = &cells[y][x]; /* клетка могла сменить тип в ветках SLTW/SOAP/MERC */
            if ((mat_id_t)c->type != PT_BASE)
                skip_move = 1;
        }
    }
    if (skip_move)
        return;
    /* диффузия концентрации (эталон, 2 попытки) */
    for (trade = 0; trade < 2; trade++) {
        int nx = x + (int)(rng_next() % 3u) - 1, ny = y + (int)(rng_next() % 3u) - 1;
        sim_cell_t *o;
        int diff;
        if (!in_bounds(nx, ny) || (nx == x && ny == y))
            continue;
        o = &cells[ny][nx];
        c = &cells[y][x];
        if (o->type == PT_BASE && c->life > o->life && c->life > 1) {
            diff = c->life - o->life;
            if (diff == 1) { o->life++; c->life--; }
            else { o->life = (int16_t)(o->life + diff / 2); c->life = (int16_t)(c->life - diff / 2); }
        }
    }
    update_water(x, y);
}

static void update_caus(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, converted = 0;
    if (c->life <= 0)
        c->life = 75;
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_GAS) {
                if (pv_at(nx, ny) > 3) {
                    /* эталон: CAUS + GAS при давлении -> 2xRFRG */
                    set_cell(nx, ny, PT_RFRG);
                    cells[ny][nx].update_frame = frame_id;
                    set_cell(x, y, PT_RFRG);
                    cells[y][x].update_frame = frame_id;
                    converted = 1;
                }
            } else if (t != PT_ACID && t != PT_CAUS && t != PT_RFRG && t != PT_RFGL &&
                       t != PT_NONE && t != PT_CLNE && t != PT_PCLN && t != PT_FOG &&
                       t != PT_RIME && !is_wall(t)) {
                if (c->life > 50) {
                    int h = acid_hardness(t);
                    if (h > 0 && rng_chance(h, 1000) && !glas_protects(nx, ny)) {
                        int nt2 = (60 - h) * 7;
                        if (nt2 < 0) nt2 = 0;
                        temp_grid[y][x] = (int16_t)(temp_grid[y][x] + nt2 > 30000 ? 30000 : temp_grid[y][x] + nt2);
                        c->life--;
                        kill_cell(nx, ny);
                    }
                } else {
                    kill_cell(x, y);
                    return;
                }
            }
        }
    }
    if (!converted)
        update_gas(x, y);
}

/* SLTW: соль, растения, рубидий и огонь (эталон SLTW.cpp) */
static void update_sltw(int x, int y)
{
    int dx, dy;
    mark_active(x, y);
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            sim_cell_t *o;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            switch (t) {
            case PT_SALT: /* эталон: SLTW + SALT -> 2xSLTW */
                if (rng_chance(1, 2000)) {
                    set_cell(nx, ny, PT_SLTW);
                    o->update_frame = frame_id;
                    mark_active(nx, ny);
                }
                break;
            case PT_PLNT: /* эталон: соль убивает растения */
                if (rng_chance(1, 40))
                    kill_cell(nx, ny);
                break;
            case PT_RBDM: case PT_LRBD: /* эталон: SLTW + RBDM/LRBD на тепле -> FIRE */
                if (temp_grid[y][x] > 120 && rng_chance(1, 100)) {
                    set_cell(x, y, PT_FIRE);
                    cells[y][x].life = 4;
                    cells[y][x].ctype = PT_WATR;
                    return;
                }
                break;
            case PT_FIRE: /* эталон: SLTW гасит огонь (4% - сама испаряется) */
                if (o->ctype != PT_WATR) {
                    kill_cell(nx, ny);
                    if (rng_chance(1, 30)) {
                        kill_cell(x, y);
                        return;
                    }
                }
                break;
            default:
                break;
            }
        }
    }
    update_water(x, y);
}


static void update_steam(int x, int y)
{
    sim_cell_t *cell = &cells[y][x];
    /* дым на открытом воздухе быстро рассеивается (в помещении живёт по life) */
    if (cell->type == PT_SMKE && !smoke_enclosed(x, y) && rng_chance(1, 5)) {
        kill_cell(x, y);
        return;
    }
    if (--cell->life <= 0) {
        kill_cell(x, y);
        return;
    }
    update_gas(x, y);
}

/* --- твёрдые v2 --- */

static void update_bcol(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int tp = temp_grid[y][x];
    mark_active(x, y);
    /* эталон: PTNM-катализатор: BCOL + WTRV -> OIL при >200C и pv>7 */
    if (tp > 2000 && pv_at(x, y) > 70) {
        static const int8_t bd8[8][2] = { {0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1} };
        int hasP = 0, hasW = 0, k;
        for (k = 0; k < 8; k++) {
            int nx = x + bd8[k][0], ny = y + bd8[k][1];
            if (!in_bounds(nx, ny))
                continue;
            if (cells[ny][nx].type == PT_PTNM) hasP = 1;
            if (cells[ny][nx].type == PT_WTRV) hasW = 1;
        }
        if (hasP && hasW) {
            set_cell(x, y, PT_OIL);
            return;
        }
    }
    /* эталон: BCOL тлеет как COAL - жизнь убывает, в конце вспыхивает огнём */
    if (tp > 2000 || neighbor_is_heat(x, y)) {
        if (c->life == 0)
            c->life = 120;
        if (--c->life <= 0) {
            set_cell(x, y, PT_FIRE);
            return;
        }
    }
    /* тяжёлый порошок (gravity 0.3): сыплется медленнее песка */
    if (((frame_id + (uint32_t)(x * 7) + (uint32_t)(y * 13)) % 3u) == 0)
        update_sand(x, y);
}

static void update_flammable(int x, int y)
{
    mat_id_t t = (mat_id_t)cells[y][x].type;
    if (t == PT_COAL) {
        if (pv_at(x, y) > 43 && rng_chance(1, 8)) { /* эталон: COAL при pv>4.3 -> BCOL */
            set_cell(x, y, PT_BCOL);
            cells[y][x].update_frame = frame_id;
            return;
        }
        /* эталон COAL.update: уголь тлеет/вспыхивает тем охотнее, чем горячее
         * (порог заметного нагрева 395K). У нас: выше 300C шанс растёт с temp. */
        int tp = temp_grid[y][x];
        if (tp > 3000) {
            mark_active(x, y);
            if (rng_chance(tp - 3000, 3000)) {
                set_cell(x, y, PT_FIRE);
                cells[y][x].update_frame = frame_id;
            }
        }
        return;
    }
    if (t == PT_WOOD && pv_at(x, y) < -100 && temp_grid[y][x] > 4600 && rng_chance(1, 6)) {
        set_cell(x, y, PT_BCOL); /* эталон: WOOD при pv<-10 и жаре -> BCOL */
        cells[y][x].update_frame = frame_id;
        return;
    }
    if (neighbor_is_heat(x, y)) {
        int fl;
        mark_active(x, y); /* не спать: реакция возможна в любой кадр */
        fl = (unsigned int)t < (unsigned int)PT_MAT_COUNT ? mat_flammable[t] : 0;
        if (fl > 0 && rng_chance(fl, 1000)) { /* эталон: шанс Flammable/1000 у тепла */
            set_cell(x, y, PT_FIRE);
            cells[y][x].update_frame = frame_id;
        }
    }
}

static void update_ice(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy;
    if (c->ctype == PT_FRZW && temp_grid[y][x] > -2720) {
        temp_grid[y][x] -= 10; /* эталон ICEI: FRZW-ctype самоохлаждается на 1K/кадр */
        mark_active(x, y); /* охлаждение: тайлу нельзя спать */
    }
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_SALT || t == PT_SLTW) {
                mark_active(x, y);
                /* эталон ICEI: тёплый лёд + соль -> 2xSLTW */
                if (temp_grid[y][x] > -210 && rng_chance(1, 200)) {
                    set_cell(nx, ny, PT_SLTW);
                    cells[ny][nx].update_frame = frame_id;
                    set_cell(x, y, PT_SLTW);
                    cells[y][x].update_frame = frame_id;
                    return;
                }
            } else if (t == PT_FRZZ) {
                mark_active(x, y);
                /* эталон ICEI: FRZZ превращает соседний лёд в FRZW-охлаждаемый */
                if (rng_chance(1, 200)) {
                    set_cell(nx, ny, PT_ICEI);
                    cells[ny][nx].ctype = PT_FRZW;
                    cells[ny][nx].update_frame = frame_id;
                }
            }
        }
    }
    if (neighbor_is_heat(x, y))
        mark_active(x, y); /* не спать у тепла */
}

/* v35: есть ли рядом (8 соседей) логический вентиль - для защиты от
 * диагональной обратной связи выход->входы в update_sprk */
static int gate_adjacent(int x, int y)
{
    int dx, dy;
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++) {
            if (!(dx || dy) || !in_bounds(x + dx, y + dy))
                continue;
            switch ((mat_id_t)cells[y + dy][x + dx].type) {
            case PT_ANDG: case PT_ORG: case PT_XORG: case PT_NOTG:
                return 1;
            default:
                break;
            }
        }
    return 0;
}

static void update_sprk(int x, int y)
{
    sim_cell_t *cell = &cells[y][x];
    int dx, dy;
    if (--cell->life <= 0) {
        if (cell->ctype != PT_NONE && cell->ctype != PT_SPRK &&
            (unsigned int)cell->ctype < (unsigned int)PT_MAT_COUNT) {
            cell->type = cell->ctype; /* искра ушла - проводник на месте, как был */
            cell->ctype = PT_NONE;
            cell->life = -12; /* кулдаун: искра не прыгает обратно сразу (life<0 тикает в process_tiles) */
            cell->update_frame = frame_id;
            mark_active(x, y);
        } else {
            kill_cell(x, y);
        }
        return;
    }
    /* искра бежит по проводникам и поджигает горючее вокруг (металл не трогает) */
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *c;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            c = &cells[ny][nx];
            t = (mat_id_t)c->type;
            if (t == PT_SPRK)
                continue; /* уже искра */
            /* v35 (логические схемы): выход вентиля (вверх/вниз) стоит по
             * диагонали к его же входам - без защиты искра выхода подпитывает
             * входы, и вентиль превращается в защёлку. Поэтому: из клетки
             * рядом с вентилем искра не идёт в логические приёмники
             * (NSCN/PSCN/INWR), а логическая искра (ctype из них же) не идёт
             * в клетки рядом с вентилями. Легитимные сигналы доходят по
             * METL-проводам и через WI FI приёмники (set_cell, не spread). */
            if ((t == PT_NSCN || t == PT_PSCN || t == PT_INWR) && gate_adjacent(x, y))
                continue;
            if ((cell->ctype == PT_NSCN || cell->ctype == PT_PSCN ||
                 cell->ctype == PT_INWR) && gate_adjacent(nx, ny))
                continue;
            /* v34: терморезисторы по эталону (SPRK.cpp): PTCT отдаёт искру
             * в NSCN только холодным (<100C), NTCT - только горячим (>100C);
             * обоим - всегда в PSCN, остальным - никогда. Искра от METL
             * нагревает PTCT/NTCT/INWR до 200C. */
            if (cell->ctype == PT_METL && (t == PT_PTCT || t == PT_NTCT || t == PT_INWR) &&
                cell->life < 4)
                temp_grid[ny][nx] = 2000;
            if ((cell->ctype == PT_PTCT || cell->ctype == PT_NTCT) && t != cell->ctype) {
                int ok = (t == PT_PSCN);
                if (t == PT_NSCN)
                    ok = (cell->ctype == PT_PTCT) ? (temp_grid[y][x] < 1000)
                                                  : (temp_grid[y][x] > 1000);
                if (!ok)
                    continue;
            }
            if (is_conductor_type(t)) {
                if (c->ctype == PT_NONE && c->life == 0 && rng_chance(1, 2)) {
                    c->ctype = c->type; /* запомнить материал под искрой */
                    c->type = PT_SPRK;
                    c->life = 6;
                    c->vx = c->vy = 0;
                    c->update_frame = frame_id;
                    mark_active(nx, ny);
                }
            } else if (is_explosive_type_raw(t)) {
                ignite_cell(nx, ny, fuse_delay(t)); /* C-4/C5/FIRW/порох от искры */
            } else if (t == PT_DESL) {
                if (rng_chance(1, 6)) { /* пары бензина от искры вспыхивают */
                    set_cell(nx, ny, PT_FIRE);
                    cells[ny][nx].update_frame = frame_id;
                }
            } else if ((unsigned int)t < (unsigned int)PT_MAT_COUNT &&
                       mat_flammable[t] >= 100 &&
                       rng_chance(mat_flammable[t], 1000)) {
                set_cell(nx, ny, PT_FIRE); /* газ/масло/etc от искры */
                cells[ny][nx].update_frame = frame_id;
            }
        }
    }
}

/* --- нейтроны и радиоактивка --- */

static void update_uranium(int x, int y)
{
    /* Эталон: нейтронов сам не испускает; но под давлением заметно греется
     * и отдаёт тепло соседям теплопроводностью (cond=150). */
    int p = pv_at(x, y);
    if (p > 4) {
        int nt = temp_grid[y][x] + p / 3;
        temp_grid[y][x] = (int16_t)(nt > 30000 ? 30000 : nt);
    }
    update_sand(x, y);
}

static void update_plutonium(int x, int y)
{
    /* Эталон: под давлением может превратиться в нейтрон (pv>0, шанс от pv). */
    int p = pv_at(x, y);
    if (p > 0 && rng_chance(1, 100) && rng_chance(p * 5, 1000)) { /* эталон PLUT: chance(1,100) && chance(5*pv,1000) */
        set_cell(x, y, PT_NEUT);
        cells[y][x].update_frame = frame_id;
        return;
    }
    update_sand(x, y);
}

static int neutron_try_move(int x, int y, int nx, int ny)
{
    sim_cell_t *src = &cells[y][x], *dst = &cells[ny][nx], tmp;
    mat_id_t dest = (mat_id_t)dst->type;
    if (!(dest == PT_NONE || dest == PT_GAS || dest == PT_SMKE || dest == PT_FIRE ||
          dest == PT_PLUT || dest == PT_URAN || dest == PT_DEUT ||
          is_liquid_type(dest)))
        return 0; /* PLUT/URAN/DEUT: нейтрон проходит насквозь (эталон PROP_NEUTPENETRATE), делит сканом update_neutron */
    if (is_liquid_type(dest)) {
        /* в жидкости нейтрон постепенно теряет энергию и греет её */
        src->life -= 1 + (int)(rng_next() % 3u);
        temp_grid[ny][nx] += 60; /* +6C за шаг: вода на пути нейтрона заметно теплеет */
        if (temp_grid[ny][nx] > 20000)
            temp_grid[ny][nx] = 20000;
    }
    tmp = *src;
    { int16_t tt = temp_grid[y][x]; temp_grid[y][x] = temp_grid[ny][nx]; temp_grid[ny][nx] = tt; } /* температура едет с частицей */
    if (dst->type != PT_NONE) {
        *src = *dst;
    } else {
        src->type = PT_NONE;
        src->life = 0;
        src->vx = src->vy = 0;
    }
    src->update_frame = frame_id;
    *dst = tmp;
    dst->update_frame = frame_id;
    mark_active(x, y);
    mark_active(nx, ny);
    return 1;
}

static void neutron_bounce(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    c->vx = (int8_t)-c->vx;
    c->vy = (int8_t)-c->vy;
}

static void plut_fission(int x, int y, int tx, int ty, sim_cell_t *self)
{
    /* Деление плутония: эффект эталонного NEUT-кейса (шанс кидает вызывающий). */
    if (rng_chance(1, 3)) {
        static const int fdirs[4][2] = { {0,-1}, {1,0}, {0,1}, {-1,0} };
        int k;
        set_cell(tx, ty, rng_chance(2, 3) ? PT_LAVA : PT_URAN);
        cells[ty][tx].update_frame = frame_id;
        for (k = 0; k < 4; k++) {
            int nx = tx + fdirs[k][0], ny = ty + fdirs[k][1];
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE &&
                rng_chance(1, 2)) {
                set_cell(nx, ny, PT_FIRE);
                cells[ny][nx].update_frame = frame_id;
            }
        }
    } else {
        set_cell(tx, ty, PT_NEUT);
        cells[ty][tx].vx = self->vx;
        cells[ty][tx].vy = self->vy;
        cells[ty][tx].update_frame = frame_id;
    }
    { int npv = pv_grid[y >> 2][x >> 2] + 30;
      pv_grid[y >> 2][x >> 2] = (int16_t)(npv > 3000 ? 3000 : npv); pv_mark(y); }
}

static void uranium_fission(int x, int y, int tx, int ty)
{
    /* Редкое деление урана от нейтрона - отклонение от эталона по просьбе
     * пользователя (в TPT уран не делится никогда). КПД низкий: клетка
     * становится лавой или плутонием, вокруг - огонь и всплеск давления. */
    static const int fdirs[4][2] = { {0,-1}, {1,0}, {0,1}, {-1,0} };
    int k;
    set_cell(tx, ty, rng_chance(1, 2) ? PT_LAVA : PT_PLUT);
    cells[ty][tx].update_frame = frame_id;
    for (k = 0; k < 4; k++) {
        int nx = tx + fdirs[k][0], ny = ty + fdirs[k][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE &&
            rng_chance(1, 3)) {
            set_cell(nx, ny, PT_FIRE);
            cells[ny][nx].update_frame = frame_id;
        }
    }
    { int npv = pv_grid[y >> 2][x >> 2] + 20;
      pv_grid[y >> 2][x >> 2] = (int16_t)(npv > 3000 ? 3000 : npv); pv_mark(y); }
}

static void neutron_hit(int x, int y, int tx, int ty)
{
    sim_cell_t *self = &cells[y][x], *tgt = &cells[ty][tx];
    mat_id_t t = (mat_id_t)tgt->type;
    switch (t) {
    case PT_PLUT: {
        /* Эталон NEUT.cpp: шанс (3+pv)/1000 на контакт; скан соседей в
         * update_neutron даёт нейтрону больше контактов, чем один удар. */
        int pp = pv_at(tx, ty);
        if (rng_chance(3 + pp, 1000))
            plut_fission(x, y, tx, ty, self);
        neutron_bounce(x, y);
        break;
    }
    case PT_URAN:
        /* Редкое деление от нейтрона (см. uranium_fission), иначе отскок. */
        if (rng_chance(1 + pv_at(tx, ty) / 25, 1000))
            uranium_fission(x, y, tx, ty);
        neutron_bounce(x, y);
        break;
    case PT_DEUT:
        deut_explode(tx, ty);
        break;
    case PT_GUNP: case PT_NITR: case PT_CLST: case PT_FWRK: case PT_BANG:
        ignite_cell(tx, ty, 1 + (int)(rng_next() % 3u));
        self->type = PT_FIRE;
        self->life = 6;
        self->vx = self->vy = 0;
        mark_active(x, y);
        break;
    case PT_BCOL: /* эталон: нейтрон превращает BCOL в SAWD (прямой удар - чаще скана) */
        if (rng_chance(1, 3))
            set_cell(tx, ty, PT_SAWD);
        neutron_bounce(x, y);
        break;
    case PT_WOOD: /* эталон NEUT: дерево нейтрон не трогает */
        neutron_bounce(x, y);
        break;
    case PT_COAL: /* эталон NEUT: COAL -> WOOD */
        if (rng_chance(1, 2))
            set_cell(tx, ty, PT_WOOD);
        neutron_bounce(x, y);
        break;
    case PT_WAX: /* наше расширение: воск нейтрон поджигает */
        if (rng_chance(1, 2))
            set_cell(tx, ty, PT_FIRE);
        kill_cell(x, y);
        break;
    case PT_OIL:
        set_cell(tx, ty, PT_FIRE);
        kill_cell(x, y);
        break;
    case PT_METL: case PT_IRON: case PT_GOLD:
        if (tgt->life == 0 && rng_chance(1, 4)) {
            tgt->ctype = tgt->type; /* искра в упаковке: металл не уничтожается */
            tgt->type = PT_SPRK;
            tgt->life = 6;
            tgt->vx = tgt->vy = 0;
            mark_active(tx, ty);
        }
        neutron_bounce(x, y);
        break;
    case PT_ICEI: case PT_SNOW:
        /* эталон NEUT: ICEI/SNOW лишь гасят скорость нейтрона (отскок) */
        neutron_bounce(x, y);
        break;
    default: /* стены и прочие твёрдые: просто отскок */
        neutron_bounce(x, y);
        break;
    }
}

static void update_neutron(int x, int y)
{
    sim_cell_t *cell = &cells[y][x];
    int tx, ty;
    if (--cell->life <= 0) {
        kill_cell(x, y);
        return;
    }
    /* Рядом DEUT: шанс взрыва на кадр, как скан 3x3 в эталонном NEUT.cpp. */
    {
        /* Эталон NEUT сканирует 3x3 каждый кадр: у нас нейтрон иначе почти не
         * успевает поделить - один удар и отскок. DEUT/PLUT/URAN - здесь. */
        int dx, dy, exploded = 0;
        for (dy = -1; dy <= 1 && !exploded; dy++) {
            for (dx = -1; dx <= 1 && !exploded; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                if (nt == PT_DEUT &&
                    rng_chance(4 + (cells[ny][nx].life > 0 ? cells[ny][nx].life : 0), 1000)) {
                    deut_explode(nx, ny);
                    exploded = 1;
                } else if (nt == PT_PLUT && rng_chance(3 + pv_at(nx, ny), 1000)) {
                    plut_fission(x, y, nx, ny, cell);
                } else if (nt == PT_URAN && rng_chance(1 + pv_at(nx, ny) / 25, 1000)) {
                    uranium_fission(x, y, nx, ny);
                } else if (nt == PT_WATR && rng_chance(3, 20)) {
                    set_cell(nx, ny, PT_DSTW); /* эталон NEUT: WATR -> DSTW */
                } else if (nt == PT_GUNP && rng_chance(3, 200)) {
                    set_cell(nx, ny, PT_DUST);
                } else if (nt == PT_DYST && rng_chance(3, 200)) {
                    set_cell(nx, ny, PT_YEST);
                } else if (nt == PT_YEST) {
                    set_cell(nx, ny, PT_DYST); /* эталон NEUT: YEST -> DYST всегда */
                } else if (nt == PT_PLEX && rng_chance(3, 200)) {
                    set_cell(nx, ny, PT_GOO);
                } else if (nt == PT_NITR && rng_chance(3, 200)) {
                    set_cell(nx, ny, PT_DESL);
                } else if (nt == PT_PLNT && rng_chance(1, 20)) {
                    set_cell(nx, ny, PT_WOOD);
                } else if ((nt == PT_DESL || nt == PT_OIL) && rng_chance(3, 200)) {
                    set_cell(nx, ny, PT_GAS);
                } else if (nt == PT_COAL && rng_chance(1, 20)) {
                    set_cell(nx, ny, PT_WOOD);
                } else if (nt == PT_BCOL && rng_chance(1, 20)) {
                    set_cell(nx, ny, PT_SAWD); /* эталон: NEUT превращает BCOL в SAWD */
                } else if (nt == PT_DUST && rng_chance(1, 20)) {
                    set_cell(nx, ny, PT_FWRK);
                } else if (nt == PT_ACID && rng_chance(1, 20)) {
                    set_cell(nx, ny, PT_ISOZ);
                } else if (nt == PT_EXOT && rng_chance(1, 20)) {
                    cell->life = 1500; /* эталон NEUT: EXOT продлевает жизнь нейтрона */
                } else if (nt == PT_TTAN && rng_chance(1, 20)) {
                    kill_cell(x, y); /* эталон NEUT: TTAN поглощает нейтрон */
                    return;
                } else if (nt == PT_RFRG && rng_chance(1, 2)) {
                    set_cell(nx, ny, rng_chance(1, 2) ? PT_GAS : PT_CAUS);
                } else if (nt == PT_RSSS) {
                    /* эталон NEUT: RSSS поглощает нейтрон и становится своим ctype */
                    uint16_t v = cells[ny][nx].ctype;
                    if (v >= 1 && v < PT_MAT_COUNT && (mat_id_t)v != PT_RSSS)
                        set_cell(nx, ny, (mat_id_t)v);
                    else
                        set_cell(nx, ny, PT_RSST);
                    kill_cell(x, y);
                    return;
                } else if (nt == PT_SEED && rng_chance(1, 2)) {
                    /* эталон NEUT: мутация гена семечка (бит в ctype) */
                    cells[ny][nx].ctype ^= (uint16_t)(1u << (rng_next() % 16u));
                    mark_active(nx, ny);
                } else if (nt == PT_BASE && temp_grid[ny][nx] > 500 && rng_chance(1, 35)) {
                    set_cell(nx, ny, PT_LRBD); /* эталон NEUT: горячий BASE -> LRBD */
                }
            }
        }
    }
    /* v32: быстрая частица (пуля) летит по клеткам, пробивает мягкое */
    { int bvx = cell->vx, bvy = cell->vy; /* try_move меняет клетки местами: vx не читать из cell */
      int ax = bvx < 0 ? -bvx : bvx;
      int ay = bvy < 0 ? -bvy : bvy;
      if (ax + ay >= 90) {
          int n = ax > ay ? ax : ay;
          int k, cx = x, cy = y;
          for (k = 1; k <= n; k++) {
              int px2 = x + (bvx * k) / n;
              int py2 = y + (bvy * k) / n;
              mat_id_t tt;
              if (px2 == cx && py2 == cy)
                  continue;
              if (!in_bounds(px2, py2)) {
                  if (px2 < 0 || px2 >= SIM_WIDTH)
                      cells[cy][cx].vx = (int8_t)-cells[cy][cx].vx;
                  if (py2 < 0 || py2 >= SIM_HEIGHT)
                      cells[cy][cx].vy = (int8_t)-cells[cy][cx].vy;
                  return;
              }
              tt = (mat_id_t)cells[py2][px2].type;
              if (tt == PT_NONE || tt == PT_GAS || tt == PT_SMKE || tt == PT_FIRE ||
                  tt == PT_PLUT || tt == PT_URAN || tt == PT_DEUT ||
                  is_liquid_type(tt)) {
                  if (!neutron_try_move(cx, cy, px2, py2))
                      break;
                  cx = px2; cy = py2;
                  if (cells[cy][cx].life <= 0) {
                      kill_cell(cx, cy);
                      return;
                  }
                  continue;
              }
              if (is_explosive_type_raw(tt)) { /* пуля поджигает взрывчатку */
                  ignite_cell(px2, py2, 1);
                  kill_cell(cx, cy);
                  return;
              }
              if ((unsigned)tt < (unsigned)PT_MAT_COUNT && acid_hardness(tt) <= 40) {
                kill_cell(px2, py2); /* пробила дерево/стекло/кирпич */
                pv_add_at(px2, py2, 25);
                cells[cy][cx].life = (int16_t)(cells[cy][cx].life - 14);
                  if (cells[cy][cx].life <= 0) {
                      kill_cell(cx, cy);
                      return;
                  }
              } else {
                  pv_add_at(cx, cy, 15);
                  kill_cell(cx, cy); /* сплющилась о металл/камень */
                  return;
              }
          }
          return;
      } }
    tx = x + cell->vx;
    ty = y + cell->vy;
    if (!in_bounds(tx, ty)) {
        if (tx < 0 || tx >= SIM_WIDTH)
            cell->vx = (int8_t)-cell->vx;
        if (ty < 0 || ty >= SIM_HEIGHT)
            cell->vy = (int8_t)-cell->vy;
        return;
    }
    if (neutron_try_move(x, y, tx, ty))
        return;
    neutron_hit(x, y, tx, ty);
}

/* v32: полноценное давление - стенки и поршень держат перепад pv:
 * поток между соседними pv-блоками закрыт, если всю границу между ними
 * занимают твёрдые клетки (газы границу пропускают). */
static int pv_cell_blocks(mat_id_t t)
{
    if (t == PT_NONE)
        return 0;
    switch (t) {
    case PT_GAS: case PT_WTRV: case PT_SMKE: case PT_FIRE: case PT_CO2:
    case PT_PLSM: case PT_O2: case PT_H2: case PT_CFLM: case PT_NBLE:
    case PT_FOG:
        return 0;
    default:
        return 1;
    }
}

static int pv_edge_blocked(int x, int y, int dx, int dy)
{
    int i;
    if (dx > 0) {
        for (i = 0; i < 4; i++) {
            int yy = y * 4 + i;
            if (!pv_cell_blocks((mat_id_t)cells[yy][x * 4 + 3].type) &&
                !pv_cell_blocks((mat_id_t)cells[yy][x * 4 + 4].type))
                return 0;
        }
        return 1;
    }
    if (dx < 0) {
        for (i = 0; i < 4; i++) {
            int yy = y * 4 + i;
            if (!pv_cell_blocks((mat_id_t)cells[yy][x * 4 - 1].type) &&
                !pv_cell_blocks((mat_id_t)cells[yy][x * 4].type))
                return 0;
        }
        return 1;
    }
    if (dy > 0) {
        for (i = 0; i < 4; i++) {
            int xx = x * 4 + i;
            if (!pv_cell_blocks((mat_id_t)cells[y * 4 + 3][xx].type) &&
                !pv_cell_blocks((mat_id_t)cells[y * 4 + 4][xx].type))
                return 0;
        }
        return 1;
    }
    for (i = 0; i < 4; i++) {
        int xx = x * 4 + i;
        if (!pv_cell_blocks((mat_id_t)cells[y * 4 - 1][xx].type) &&
            !pv_cell_blocks((mat_id_t)cells[y * 4][xx].type))
            return 0;
    }
    return 1;
}

static void pressure_rows_fn(int lo, int hi, void *ctx)
{
    int x, y;
    (void)ctx;
    for (y = lo; y < hi; y++) {
        int row_on = 0;
        if (!pv_row_cur[y] && !(y > 0 && pv_row_cur[y - 1]) &&
            !(y + 1 < PV_H && pv_row_cur[y + 1]))
            continue; /* строка и соседи пусты: диффузии не будет */
        for (x = 0; x < PV_W; x++) {
            int p = pv_grid[y][x];
            int avg, d, step, dec;
            { int sum = 0, n = 0; /* v32: закрытые стенки соседей не учитываем */
              if (x > 0 && !pv_edge_blocked(x, y, -1, 0)) { sum += pv_grid[y][x - 1]; n++; }
              if (x + 1 < PV_W && !pv_edge_blocked(x, y, 1, 0)) { sum += pv_grid[y][x + 1]; n++; }
              if (y > 0 && !pv_edge_blocked(x, y, 0, -1)) { sum += pv_grid[y - 1][x]; n++; }
              if (y + 1 < PV_H && !pv_edge_blocked(x, y, 0, 1)) { sum += pv_grid[y + 1][x]; n++; }
              avg = n ? sum / n : p;
            }
            if (p == 0 && avg == 0)
                continue; /* пустая область: ни диффузии, ни rng */
            d = avg - p;
            step = d / 4;
            if (step == 0 && d != 0 && rng_chance(d > 0 ? d : -d, 4))
                step = d > 0 ? 1 : -1; /* иначе диффузия встаёт при |avg-p| < 4 */
            p += step;
            dec = p / 32;
            if (dec == 0 && p > 0 && rng_chance(p, 32))
                dec = 1; /* иначе распад останавливается на pv=31 навсегда */
            if (dec == 0 && p < 0 && rng_chance(-p, 32))
                dec = -1; /* разрежение тоже распадается к нулю (эталон: pv может быть < 0) */
            p -= dec;
            pv_grid[y][x] = (int16_t)p;
            if (p)
                row_on = 1;
        }
        if (row_on)
            pv_row_next[y] = 1;
    }
}

static void pressure_step(void)
{
    memcpy(pv_row_cur, pv_row_next, sizeof(pv_row_cur));
    memset(pv_row_next, 0, sizeof(pv_row_next));
    { int ry, any_pv = 0;
      for (ry = 0; ry < PV_H; ry++) if (pv_row_cur[ry]) { any_pv = 1; break; }
      if (!any_pv)
          return; /* давления нигде нет: воркеры не будим */ }
    /* На Вите строки делят все три ядра; соседние строки читаются на лету -
     * гонка только по значениям pv, поле остаётся ограниченным. */
    sim_parallel_range(0, PV_H, pressure_rows_fn, NULL);
}

/* Источники тепла/давления и теплопроводность по эталону (Simulation.cpp):
 * клетка с вероятностью chance(HeatConduct,250) сначала обменивается с
 * "воздухом" (комнатная температура, alpha<=0.04), затем все непустые
 * не-изоляторы (HeatConduct>0) соседи 3x3 приводятся к равновесной
 * температуре, средневзвешенной по HeatCapacity. Тайлы при этом держим
 * "горячими" (tile_thermal), пока в них есть источник тепла или температура
 * заметно отклонилась от комнатной, - иначе статичная сцена засыпала и
 * тепло через металл не передавалось вовсе. */
/* Гейт эталона chance(cond,250) на хеше позиции/кадра: без общего RNG и
 * без деления %250 на каждую клетку (тепло - главный потребитель CPU). */
static int hash_gate(int x, int y, int cond)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
                 (uint32_t)frame_id * 974634721u;
    h ^= h >> 13;
    h *= 1274126177u;
    return (int)(((h >> 16) & 0xFFFFu) * 250u >> 16) < cond;
}

/* v33: конструкционные металлы (плавятся в LAVA целиком, не точкой) */
static int is_metal_type(mat_id_t t)
{
    switch (t) {
    case PT_METL: case PT_IRON: case PT_GOLD: case PT_TTAN: case PT_TUNG:
    case PT_BMTL: case PT_BRMT: case PT_PTNM: case PT_PSCN: case PT_NSCN:
    case PT_INWR:
        return 1;
    default:
        return 0;
    }
}

static void thermal_tiles(int ty_lo, int ty_hi)
{
    static const int8_t d8[8][2] = { {0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1} };
    int ty, tx;
    for (ty = ty_lo; ty < ty_hi; ty++) {
        int y0 = ty << TILE_SHIFT;
        int y, xi;
        for (tx = 0; tx < TILE_COLS; tx++) {
            int x0, hot = 0, sens = 0;
            if (!tile_active[ty][tx] && !tile_thermal[ty][tx])
                continue;
            tile_dirty[ty] = 1; /* тепло могло поменять температуры/типы в этом тайле */
            x0 = tx << TILE_SHIFT;
            for (y = y0; y < y0 + (1 << TILE_SHIFT); y++) {
                for (xi = 0; xi < (1 << TILE_SHIFT); xi++) {
                    int x = x0 + xi;
                    mat_id_t t = (mat_id_t)cells[y][x].type;
                    int cur;
                    if (t == PT_NONE || (unsigned int)t >= (unsigned int)PT_MAT_COUNT)
                        continue;
                    if (t == PT_FIRE)
                        temp_grid[y][x] = 15000; /* пламя греет до 1500C: METL/GOLD/IRON плавятся */
                    else if (t == PT_PLSM)
                        temp_grid[y][x] = 28000; /* плазма - источник тепла */
                    else if (t == PT_CFLM)
                        temp_grid[y][x] = -2730; /* холодное пламя держит абсолютный ноль */
                    else if (t == PT_LNTG) {
                        temp_grid[y][x] = mat_default_temp[PT_LNTG]; /* LN2 держит -203C */
                        if (neighbor_is_heat(x, y)) { /* кипит от огня/лавы/плазмы/искры */
                            cells[y][x].type = PT_NONE;
                            cells[y][x].life = 0;
                            cells[y][x].vx = cells[y][x].vy = 0;
                            cells[y][x].ctype = PT_NONE;
                            mark_active(x, y);
                            continue;
                        }
                    }
                    else if (t == PT_LAVA)
                        temp_grid[y][x] = mat_default_temp[PT_LAVA]; /* эталон: 1795K */
                    else if (t == PT_SPRK)
                        temp_grid[y][x] = 6000;
                    cur = temp_grid[y][x];
                    if (t == PT_FIRE || t == PT_LAVA || t == PT_SPRK || t == PT_PLSM)
                        hot = 1;
                    else if (cur > 221 || cur < 219) /* бодрствуем, пока хоть на 0.2C не ambient(220): иначе фронт тепла встаёт на границе тайлов */
                        hot = 1;
                    if (mat_high_trans[t] != PT_NONE || mat_low_trans[t] != PT_NONE ||
                        mat_flammable[t] > 0 || t == PT_COAL)
                        sens = 1;
                    if (mat_heat_conduct[t] != 0) { /* изолятор: равновесие не считаем */
                        int nxs[8], nys[8], nhc[8], nn = 0, k, uneven = 0;
                        int need_ex = (cur != 220);
                        if (!need_ex) { /* комнатная клетка: обмен нужен, только если сосед иной температуры */
                            for (k = 0; k < 8; k++) {
                                int nx2 = x + d8[k][0], ny2 = y + d8[k][1];
                                mat_id_t nt2;
                                if (!in_bounds(nx2, ny2))
                                    continue;
                                nt2 = (mat_id_t)cells[ny2][nx2].type;
                                if (nt2 != PT_NONE && (unsigned int)nt2 < (unsigned int)PT_MAT_COUNT &&
                                    mat_heat_conduct[nt2] != 0 && temp_grid[ny2][nx2] != cur) {
                                    need_ex = 1;
                                    break;
                                }
                            }
                        }
                        if (need_ex) {
                        for (k = 0; k < 8; k++) {
                            int nx = x + d8[k][0], ny = y + d8[k][1];
                            mat_id_t nt;
                            if (!in_bounds(nx, ny))
                                continue;
                            nt = (mat_id_t)cells[ny][nx].type;
                            if (nt == PT_NONE || (unsigned int)nt >= (unsigned int)PT_MAT_COUNT ||
                                mat_heat_conduct[nt] == 0)
                                continue; /* пусто или изолятор (HeatConduct==0) */
                            nxs[nn] = nx; nys[nn] = ny; nhc[nn] = mat_heatcap100[nt]; nn++;
                            if (temp_grid[ny][nx] != cur)
                                uneven = 1;
                        }
                        if ((cur != 220 || uneven) &&
                            hash_gate(x, y, mat_heat_conduct[t]) && /* гейт эталона */
                            (uneven || (t != PT_FIRE && t != PT_LAVA && t != PT_SPRK && t != PT_PLSM))) { /* равномерное поле источника тепла не считаем: температура и так форсится */
                            /* гейт эталона пройден: chance(HeatConduct,250) */
                            int hc100 = mat_heatcap100[t];
                            if (hc100 >= 10 && t != PT_LNTG) { /* LN2 не тянется к комнатной: холод только от соседей */
                                int gap = 220 - cur;
                                int st = gap * 4 / hc100; /* alpha = min(0.04, 0.4*hc)/hc */
                                if (st == 0 && gap != 0)
                                    st = gap > 0 ? 1 : -1; /* иначе целочисленное деление морозит температуру у 216..224 */
                                cur += st;
                            }
                            else if (t != PT_LNTG)
                                cur += (220 - cur) * 2 / 5;
                            if (uneven && nn) {
                                long sum_ht = (long)cur * hc100;
                                int sum_hc = hc100, pt;
                                for (k = 0; k < nn; k++) {
                                    sum_ht += (long)temp_grid[nys[k]][nxs[k]] * nhc[k];
                                    sum_hc += nhc[k];
                                }
                                /* стохастическое округление: без него целочисленное равновесие
                                 * стирает микроприросты на плоских участках и фронт тепла встаёт */
                                pt = (int)((sum_ht + (sum_hc > 1 ? (long)(rng_next() % (uint32_t)sum_hc) : 0)) / sum_hc);
                                if (t != PT_LNTG)

                                    temp_grid[y][x] = (int16_t)pt;
                                for (k = 0; k < nn; k++)
                                    if ((mat_id_t)cells[nys[k]][nxs[k]].type != PT_LNTG)

                                        temp_grid[nys[k]][nxs[k]] = (int16_t)pt;
                                cur = pt;
                            } else {
                                temp_grid[y][x] = (int16_t)cur;
                            }
                        }
                        } /* need_ex */
                    }
                    if (t == PT_GAS || t == PT_SMKE || t == PT_WTRV) {
                        int pv = pv_grid[y >> 2][x >> 2] + 5; /* пар/газ давят (поршень); +10 было слишком: плотный газ самонагревался до pv~1000 и превращался в OIL */
                        pv_grid[y >> 2][x >> 2] = (int16_t)(pv > 3000 ? 3000 : pv);
                        pv_mark(y);
                    } else if (t == PT_FIRE) {
                        int pv = pv_grid[y >> 2][x >> 2] + 8;
                        pv_grid[y >> 2][x >> 2] = (int16_t)(pv > 3000 ? 3000 : pv);
                        pv_mark(y);
                    }
                }
            }
            if (hot) {
                tile_thermal_next[ty][tx] = 1;
                if (ty > 0) { tile_thermal_next[ty - 1][tx] = 1; tile_dirty[ty - 1] = 1; }
                if (ty + 1 < TILE_ROWS) { tile_thermal_next[ty + 1][tx] = 1; tile_dirty[ty + 1] = 1; }
                if (tx > 0) tile_thermal_next[ty][tx - 1] = 1;
                if (tx + 1 < TILE_COLS) tile_thermal_next[ty][tx + 1] = 1;
                if (sens)
                    mark_active(x0 + 4, y0 + 4); /* переходы по температуре пройдут со следующего кадра */
            }
        }
    }
}

#define TH_CHUNK_ROWS 2
static volatile int th_chunk_next;
static int th_nchunks;
static void thermal_thread_fn(int lo, int hi, void *ctx)
{
    (void)lo;
    (void)hi;
    (void)ctx;
    for (;;) { /* диапазон игнорируем: чанки забираем динамически */
        int c = __sync_fetch_and_add(&th_chunk_next, 1);
        int y0, y1;
        if (c >= th_nchunks)
            break;
        y0 = c * TH_CHUNK_ROWS;
        y1 = y0 + TH_CHUNK_ROWS;
        if (y1 > TILE_ROWS)
            y1 = TILE_ROWS;
        thermal_tiles(y0, y1);
    }
}

/* v33: тепло в металле распределяется по всему связному телу за один кадр:
 * каждый компонент металла, задетый тёплыми/активными тайлами, приводится
 * к своей средней (взвешенной по теплоёмкости) температуре. Тело металла
 * становится изотермичным: огонь прогревает его целиком, и плавится оно
 * целиком при достижении температуры плавления, а не точечно. */
static uint8_t metal_seen[SIM_HEIGHT][SIM_WIDTH];
static int32_t metal_comp[SIM_WIDTH * SIM_HEIGHT]; /* v33-аудит: компонент может быть на всю сетку */

static void metal_equalize_components(void)
{
    static const int8_t m8[8][2] = { {0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1} };
    int tx, ty, x, y;
    memset(metal_seen, 0, sizeof(metal_seen));
    for (ty = 0; ty < TILE_ROWS; ty++)
        for (tx = 0; tx < TILE_COLS; tx++) {
            int x0, y0;
            if (!tile_thermal[ty][tx] && !tile_thermal_next[ty][tx])
                continue;
            x0 = tx << TILE_SHIFT; y0 = ty << TILE_SHIFT;
            for (y = y0; y < y0 + (1 << TILE_SHIFT); y++)
                for (x = x0; x < x0 + (1 << TILE_SHIFT); x++) {
                    int cn, i, mean;
                    long sum_ht = 0;
                    int sum_hc = 0;
                    if (metal_seen[y][x] || temp_grid[y][x] == 220 ||
                        !is_metal_type((mat_id_t)cells[y][x].type))
                        continue;
                    /* BFS связной компоненты (8-связность) */
                    cn = 0;
                    metal_comp[cn++] = y * SIM_WIDTH + x;
                    metal_seen[y][x] = 1;
                    for (i = 0; i < cn; i++) {
                        int cur = metal_comp[i];
                        int cx = cur % SIM_WIDTH, cy = cur / SIM_WIDTH, k;
                        mat_id_t ct = (mat_id_t)cells[cy][cx].type;
                        sum_ht += (long)temp_grid[cy][cx] *
                                  mat_heatcap100[(unsigned int)ct];
                        sum_hc += mat_heatcap100[(unsigned int)ct];
                        for (k = 0; k < 8; k++) {
                            int nx = cx + m8[k][0], ny = cy + m8[k][1];
                            if (!in_bounds(nx, ny) || metal_seen[ny][nx] ||
                                !is_metal_type((mat_id_t)cells[ny][nx].type))
                                continue;
                            metal_seen[ny][nx] = 1;
                            if (cn < SIM_WIDTH * SIM_HEIGHT)
                                metal_comp[cn++] = ny * SIM_WIDTH + nx;
                        }
                    }
                    mean = sum_hc ? (int)(sum_ht / sum_hc) : 220;
                    for (i = 0; i < cn; i++) {
                        int cur = metal_comp[i];
                        int cx = cur % SIM_WIDTH, cy = cur / SIM_WIDTH;
                        if (temp_grid[cy][cx] != (int16_t)mean) {
                            temp_grid[cy][cx] = (int16_t)mean;
                            mark_active(cx, cy);
                            tile_thermal_next[cy >> TILE_SHIFT][cx >> TILE_SHIFT] = 1;
                        }
                    }
                }
        }
}

static void thermal_step(void)
{
    int i, any = 0;
    memset(tile_thermal_next, 0, sizeof(tile_thermal_next));
    for (i = 0; i < TILE_ROWS * TILE_COLS; i++)
        if (((const uint8_t *)tile_active)[i] || ((const uint8_t *)tile_thermal)[i]) { any = 1; break; }
    if (any) {
        /* Тепло разбирают все ядра динамическими чанками тайлов; записи в
         * соседние тайлы - только байты 1 и соседние температуры: гонки безвредны. */
        th_chunk_next = 0;
        th_nchunks = (TILE_ROWS + TH_CHUNK_ROWS - 1) / TH_CHUNK_ROWS;
        sim_parallel_range(0, TILE_ROWS, thermal_thread_fn, NULL);
    } /* иначе: активных тайлов нет - тепло не считаем и воркеров не будим */
    if (any)
        metal_equalize_components(); /* v33: изотермичность металлических тел */
    memcpy(tile_thermal, tile_thermal_next, sizeof(tile_thermal));
}

/* v33: тело металла прогрето равномерно? Среднее по себе и металлическим
 * соседям в окне 5x5 - не ниже 90% температуры плавления. Клетка без
 * металлических соседей плавится по собственной температуре. */
static int metal_body_hot(int x, int y, int hi_temp)
{
    int sum = temp_grid[y][x], cnt = 1, dx, dy;
    for (dy = -2; dy <= 2; dy++)
        for (dx = -2; dx <= 2; dx++) {
            int nx, ny;
            if (!dx && !dy)
                continue;
            nx = x + dx; ny = y + dy;
            if (in_bounds(nx, ny) && is_metal_type((mat_id_t)cells[ny][nx].type)) {
                sum += temp_grid[ny][nx];
                cnt++;
            }
        }
    return cnt <= 1 || sum >= (hi_temp - hi_temp / 10) * cnt;
}

/* Переходы по температуре (0.1C): табличные High/LowTemperature эталона.
 * 1 = клетка превратилась, switch пропускаем. Температура при смене типа
 * сохраняется (как в эталоне). */
static int apply_temp_transition(int x, int y, mat_id_t type)
{
    sim_cell_t *cell = &cells[y][x];
    int tp = temp_grid[y][x];
    if (type == PT_LNTG && tp > -1962) { /* эталон: LN2 выше 77K испаряется */
        kill_cell(x, y);
        return 1;
    }
    if (is_explosive_type_raw(type) && cell->life > 0)
        return 0; /* горит фитиль - переход не гасит запал */
    if (is_explosive_type_raw(type) && (unsigned int)type < (unsigned int)PT_MAT_COUNT &&
        mat_high_trans[type] == PT_FIRE && tp >= mat_high_temp[type]) {
        explode_at(x, y, explosion_power(type)); /* C-4/C5/порох от нагрева детонируют */
        return 1;
    }
    {
        int tr = (unsigned int)type < (unsigned int)PT_MAT_COUNT ? mat_high_trans[type] : PT_NONE;
        if (tr != PT_NONE && tp >= mat_high_temp[type]) {
            /* v33: металл плавится только когда всё тело у точки плавления,
             * точечный прогар огнём запрещён - тепло сначала расходится */
            if (tr == PT_LAVA && is_metal_type(type) &&
                !metal_body_hot(x, y, mat_high_temp[type]))
                return 0;
            set_cell(x, y, (mat_id_t)tr);
            temp_grid[y][x] = (int16_t)tp;
            cell->update_frame = frame_id;
            return 1;
        }
        tr = (unsigned int)type < (unsigned int)PT_MAT_COUNT ? mat_low_trans[type] : PT_NONE;
        if (tr != PT_NONE && tp < mat_low_temp[type]) {
            set_cell(x, y, (mat_id_t)tr);
            temp_grid[y][x] = (int16_t)tp;
            cell->update_frame = frame_id;
            return 1;
        }
    }
    return 0;
}

static void shift_cell_into(int sx, int sy, int dx, int dy)
{
    sim_cell_t tmp = cells[sy][sx];
    cells[dy][dx] = tmp;
    temp_grid[dy][dx] = temp_grid[sy][sx]; temp_grid[sy][sx] = 220; /* температура едет с частицей */
    cells[dy][dx].update_frame = frame_id;
    cells[sy][sx].type = PT_NONE;
    cells[sy][sx].life = 0;
    cells[sy][sx].vx = 0;
    cells[sy][sx].vy = 0;
    cells[sy][sx].update_frame = frame_id;
    mark_active(sx, sy);
    mark_active(dx, dy);
}

static int piston_pushable(mat_id_t t)
{
    if (t == PT_NONE || t == PT_PSTN || t == PT_SPRK || t == PT_NEUT)
        return 0;
    if (is_wall(t))
        return 0;
    if ((unsigned int)t < (unsigned int)PT_MAT_COUNT &&
        mat_table[t].state == MAT_STATE_SOLID)
        return 0;
    return 1;
}

static int fan_gaslike(mat_id_t t)
{
    return t == PT_FIRE || t == PT_SMKE ||
           ((unsigned int)t < (unsigned int)PT_MAT_COUNT &&
            mat_table[t].state == MAT_STATE_GAS);
}

static void update_fan(int x, int y)
{
    /* PT_WL_FAN: вентилятор сдувает газы, дым и пламя во все стороны от себя.
     * В плотном потоке сдвигает цепочку клеток к пустому месту (как поршень),
     * до трёх клеток за кадр - иначе в плотном газе обмен клетками ничего не двигает. */
    int dx, dy;
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            int cx, cy, rep;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            cx = nx;
            cy = ny;
            for (rep = 0; rep < 5; rep++) {
                int tx2 = cx + dx, ty2 = cy + dy;
                int k, shifted = 0;
                if (!fan_gaslike((mat_id_t)cells[cy][cx].type))
                    break;
                if (!in_bounds(tx2, ty2))
                    break;
                if (try_move(cx, cy, tx2, ty2)) {
                    cx = tx2;
                    cy = ty2;
                    continue;
                }
                for (k = 1; k <= 24 && !shifted; k++) {
                    int ax = cx + dx * k, ay = cy + dy * k;
                    mat_id_t t2;
                    if (!in_bounds(ax, ay))
                        break;
                    t2 = (mat_id_t)cells[ay][ax].type;
                    if (fan_gaslike(t2))
                        continue;
                    if (t2 == PT_NONE) {
                        int jj;
                        for (jj = 0; jj < k; jj++) {
                            int sx2 = cx + dx * (k - 1 - jj), sy2 = cy + dy * (k - 1 - jj);
                            int ddx = sx2 + dx, ddy = sy2 + dy;
                            cells[ddy][ddx] = cells[sy2][sx2];
                            temp_grid[ddy][ddx] = temp_grid[sy2][sx2];
                            cells[ddy][ddx].update_frame = frame_id;
                            mark_active(ddx, ddy);
                        }
                        cells[cy][cx].type = PT_NONE;
                        cells[cy][cx].life = 0;
                        cells[cy][cx].vx = cells[cy][cx].vy = 0;
                        cells[cy][cx].update_frame = frame_id;
                        mark_active(cx, cy);
                        shifted = 1;
                    }
                    break;
                }
                if (!shifted)
                    break;
                cx += dx;
                cy += dy;
            }
        }
    }
}

static void update_bomb(int x, int y)
{
    /* Эталон BOMB: взрывается при касании любой частицы (стены - не частицы). */
    int dx, dy;
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(x + dx, y + dy))
                continue;
            t = (mat_id_t)cells[y + dy][x + dx].type;
            if (t == PT_NONE || t == PT_BOMB || t == PT_EMBR || t == PT_DMND ||
                t == PT_CLNE || t == PT_PCLN || t == PT_BCLN || t == PT_VIBR ||
                is_wall(t))
                continue;
            explode_at(x, y, 9);
            return;
        }
    }
    if (is_powder_type((mat_id_t)cells[y][x].type))
        update_sand(x, y); /* бомба сыпучая: может скатиться и коснуться */
}

static void update_thunder(int x, int y)
{
    /* THDR: молния. Падает вниз, сканирует 5x5 вокруг себя (эталон):
     * проводник рядом становится SPRK, и молния гаснет в нём; остальным -
     * всплеск давления, горючее может вспыхнуть, взрывчатка детонирует. */
    sim_cell_t *cell = &cells[y][x];
    int rx, ry, sparked = 0;
    if (--cell->life <= 0) {
        kill_cell(x, y);
        return;
    }
    for (ry = -2; ry <= 2 && !sparked; ry++) {
        for (rx = -2; rx <= 2 && !sparked; rx++) {
            int nx = x + rx, ny = y + ry;
            sim_cell_t *c;
            mat_id_t t;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            c = &cells[ny][nx];
            t = (mat_id_t)c->type;
            if (t == PT_WATR || t == PT_SLTW)
                continue; /* эталон исключает воду из разряда */
            if ((unsigned int)t < (unsigned int)PT_MAT_COUNT && is_conductor_type(t) &&
                c->ctype == PT_NONE && c->life == 0) {
                c->ctype = c->type;
                c->type = PT_SPRK;
                c->life = 4;
                c->vx = c->vy = 0;
                c->update_frame = frame_id;
                mark_active(nx, ny);
                sparked = 1;
            }
        }
    }
    if (sparked) {
        kill_cell(x, y);
        return;
    }
    for (ry = -2; ry <= 2; ry++) {
        for (rx = -2; rx <= 2; rx++) {
            int nx = x + rx, ny = y + ry;
            mat_id_t t;
            if (!in_bounds(nx, ny))
                continue;
            t = (mat_id_t)cells[ny][nx].type;
            if (t == PT_NONE || t == PT_THDR)
                continue;
            { int npv = pv_grid[ny >> 2][nx >> 2] + 25;
              pv_grid[ny >> 2][nx >> 2] = (int16_t)(npv > 3000 ? 3000 : npv); pv_mark(ny); }
            if (is_explosive_type_raw(t))
                ignite_cell(nx, ny, 1);
            else if ((unsigned int)t < (unsigned int)PT_MAT_COUNT && mat_flammable[t] > 0 &&
                     rng_chance(1, 4))
                set_cell(nx, ny, PT_FIRE);
        }
    }
    {
        int tx = x + cell->vx, ty = y + 1; /* vy всегда +1 (см. set_cell) */
        if (!in_bounds(tx, ty) || !try_move(x, y, tx, ty))
            kill_cell(x, y);
    }
}


/* --- Двигатель с коленвалом v27 ---
 * Поршень PSTN любого размера (клетки относительно пальца шатуна) +
 * шатун (METL, палец->кривошип) + коленвал (маховик METL вокруг DMND-
 * ступицы). Кинематика ползун-кривошип: палец на оси цилиндра, кривошип
 * радиуса crank_r. Пар за поршнем (pv) даёт момент только на рабочем
 * ходу; маховик (omega) проносит мёртвые точки. */
#define ENG_MAX 8
#define ENG_WHEEL_MAX 768
#define ENG_PISTON_MAX 1200
#define ENG_ROD_MAX 512
typedef struct {
    uint8_t active;
    int8_t ux, uy, bx, by; /* u - ось к коленвалу, b - перпендикуляр вниз */
    int16_t ox, oy;        /* ось коленвала */
    int16_t crank_r, rod_len, wheel_r;
    float theta, prev_theta, omega;
    int16_t pin_x, pin_y, prev_pin_x, prev_pin_y;
    int16_t hcx, hcy; /* центр головки поршня rel пальца */
    int16_t wheel_n; int16_t wdx[ENG_WHEEL_MAX], wdy[ENG_WHEEL_MAX];
    /* v38: маховик запоминает клетки, которые положил сам (won_*): чужой
     * твёрдый металл (стенки цилиндра, стойка, патрубок) колесо не стирает
     * и не перекрывает - раньше clear снимал любой METL на дугеprev_theta. */
    int16_t won_x[ENG_WHEEL_MAX], won_y[ENG_WHEEL_MAX];
    int16_t won_n;
    float inertia;       /* v38: инерция маховика ~ числу его клеток */
    int16_t pist_n; int16_t pdx[ENG_PISTON_MAX], pdy[ENG_PISTON_MAX];
    int16_t rod_n; int16_t rax[ENG_ROD_MAX], ray[ENG_ROD_MAX];
    int16_t back_n; int16_t bdx[64], bdy[64]; /* точки замера pv за поршнем */
    int16_t front_n; int16_t fdx[64], fdy[64]; /* v32: точки замера pv перед поршнем */
    /* v37: четырёхтактная надстройка (клапаны, свеча, общий коленвал) */
    int8_t group;        /* >0: двигатели группы делят omega (один коленвал) */
    float ph_off;        /* сдвиг фазы цикла: phi = theta_tot + ph_off (mod 4pi) */
    float theta_tot;     /* суммарный угол [0,4pi) - виден второй оборот */
    float prev_phi;      /* фаза цикла в прошлом кадре (пересечение зажигания) */
    int16_t plug_x, plug_y; /* клетка свечи в мире, (-1,-1) - нет */
    int16_t spark_cd;    /* кулдаун стартовой искры, кадров */
    int16_t vax[2], vay[2]; /* якоря клапанов: центр диска при lift=0 */
    int8_t vlast[2];    /* последняя отрисованная высота подъёма (-1 нет) */
    uint8_t has_valves;
} engine_t;
static engine_t engines[ENG_MAX];

void engines_reset(void) { memset(engines, 0, sizeof(engines)); }

static int eng_round(float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }

static void eng_erase_cell(int x, int y)
{
    sim_cell_t *c;
    if (!in_bounds(x, y))
        return;
    c = &cells[y][x];
    c->type = PT_NONE; c->life = 0; c->vx = 0; c->vy = 0; c->ctype = 0;
    c->update_frame = frame_id;
    mark_active(x, y);
}

static void eng_clear_cell(int x, int y, mat_id_t expect)
{
    sim_cell_t *c;
    if (!in_bounds(x, y))
        return;
    c = &cells[y][x];
    /* v33: искра, севшая на металл колеса/шатуна, стирается вместе с ним -
     * иначе она живёт дальше, плодится по соседним спицам и после смерти
     * оставляет статичный металл-призрак в диске маховика. */
    if ((mat_id_t)c->type == expect ||
        (c->type == PT_SPRK && (mat_id_t)c->ctype == expect))
        eng_erase_cell(x, y);
}

static int eng_is_gaslike(mat_id_t t)
{
    return t == PT_GAS || t == PT_WTRV || t == PT_SMKE || t == PT_FIRE ||
           t == PT_CO2 || t == PT_PLSM || t == PT_O2 || t == PT_H2 || t == PT_CFLM;
}

static void eng_place_cell(int x, int y, mat_id_t t, int force_gas)
{
    sim_cell_t *c;
    mat_id_t cur;
    if (!in_bounds(x, y))
        return;
    c = &cells[y][x];
    cur = (mat_id_t)c->type;
    if (cur == PT_NONE || (force_gas && eng_is_gaslike(cur)) ||
        (cur == PT_SPRK && (mat_id_t)c->ctype == t)) { /* v33: спица перерисовывается поверх искры */
        set_cell(x, y, t);
        c->update_frame = frame_id;
    }
}

/* Поршень двигателя вытесняет пар и жидкости (цилиндр не «проедается» конденсатом) */
static void eng_place_piston_cell(int x, int y)
{
    sim_cell_t *c;
    mat_id_t cur;
    if (!in_bounds(x, y))
        return;
    c = &cells[y][x];
    cur = (mat_id_t)c->type;
    if (cur == PT_NONE || cur == PT_PSTN || cur == PT_SPRK || eng_is_gaslike(cur) || is_liquid_type(cur)) { /* v33: поршень давит искру */
        set_cell(x, y, PT_PSTN);
        c->update_frame = frame_id;
    }
}

/* Координата пальца вдоль оси u относительно оси коленвала (локально). */
static float eng_pin_a(const engine_t *e, float th)
{
    float pb = e->crank_r * sinf(th);
    float pa = e->crank_r * cosf(th);
    float d = (float)e->rod_len * (float)e->rod_len - pb * pb;
    if (d < 0) d = 0;
    return pa - sqrtf(d);
}

static void eng_pin_world(const engine_t *e, float th, int *px, int *py)
{
    float A = eng_pin_a(e, th);
    *px = eng_round(e->ox + e->ux * A);
    *py = eng_round(e->oy + e->uy * A);
}

static void eng_crankpin_world(const engine_t *e, float th, int *px, int *py)
{
    float pa = e->crank_r * cosf(th), pb = e->crank_r * sinf(th);
    *px = eng_round(e->ox + e->ux * pa + e->bx * pb);
    *py = eng_round(e->oy + e->uy * pa + e->by * pb);
}

static void eng_wheel_pos(const engine_t *e, float th, int i, int *px, int *py)
{
    float c = cosf(th), s = sinf(th);
    float lx = e->wdx[i], ly = e->wdy[i];
    float wx = c * lx - s * ly, wy = s * lx + c * ly;
    *px = eng_round(e->ox + e->ux * wx + e->bx * wy);
    *py = eng_round(e->oy + e->uy * wx + e->by * wy);
}

static void eng_draw_wheel(engine_t *e, float th)
{
    int i;
    e->won_n = 0;
    for (i = 0; i < e->wheel_n; i++) {
        int x, y;
        mat_id_t cur;
        eng_wheel_pos(e, th, i, &x, &y);
        if (!in_bounds(x, y))
            continue;
        cur = (mat_id_t)cells[y][x].type;
        /* v38: колесо кладёт металл только на пустое/газ/свою искру и
         * запоминает placement в won_* - чужой твёрдый металл не трогает */
        if (cur == PT_NONE || eng_is_gaslike(cur) ||
            (cur == PT_SPRK && (mat_id_t)cells[y][x].ctype == PT_METL)) {
            eng_place_cell(x, y, PT_METL, 1);
            e->won_x[e->won_n] = (int16_t)x;
            e->won_y[e->won_n] = (int16_t)y;
            e->won_n++;
        }
    }
}

/* v38: снимаем только тот металл, который маховик кладал сам (won_*);
 * раньше удалялся любой METL на дуге прошлого угла - колесо подъедало
 * стенки цилиндра, стойку и патрубки, которые не его. */
static void eng_clear_wheel(engine_t *e)
{
    int i;
    for (i = 0; i < e->won_n; i++) {
        int x = e->won_x[i], y = e->won_y[i];
        sim_cell_t *c = &cells[y][x];
        /* v33: искра, севшая на металл колеса, стирается вместе с ним */
        if ((mat_id_t)c->type == PT_METL ||
            (c->type == PT_SPRK && (mat_id_t)c->ctype == PT_METL))
            eng_erase_cell(x, y);
    }
    e->won_n = 0;
}

static void eng_draw_rod(engine_t *e, int x0, int y0, int x1, int y1)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0; /* dy<=0 для Брезенхема */
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, x = x0, y = y0, n = 0;
    (void)y1;
    for (;;) {
        if (n < ENG_ROD_MAX) { e->rax[n] = (int16_t)x; e->ray[n] = (int16_t)y; n++; }
        eng_place_cell(x, y, PT_METL, 1);
        if (x == x1 && y == y1)
            break;
        { int e2 = 2 * err;
          if (e2 >= dy) { err += dy; x += sx; }
          if (e2 <= dx) { err += dx; y += sy; } }
    }
    e->rod_n = (int16_t)n;
}

static void eng_world_at(const engine_t *e, int a, int b, int *x, int *y)
{
    *x = e->ox + e->ux * a + e->bx * b;
    *y = e->oy + e->uy * a + e->by * b;
}

static engine_t *engine_create(int ox, int oy, int ux, int uy,
                               int crank_r, int rod_len, int wheel_r, float theta0,
                               const int16_t *pdx, const int16_t *pdy, int pist_n,
                               int pin_x, int pin_y, int frame_len,
                               int draw_cyl, int inlet_to_y)
{
    engine_t *e = NULL;
    int i, amin = 1000000, amax = -1000000, bmin = 1000000, bmax = -1000000;
    for (i = 0; i < ENG_MAX; i++)
        if (!engines[i].active) { memset(&engines[i], 0, sizeof(engine_t)); e = &engines[i]; break; }
    if (!e || pist_n > ENG_PISTON_MAX || crank_r < 1 || rod_len <= crank_r || wheel_r <= crank_r)
        return NULL;
    e->ux = (int8_t)ux; e->uy = (int8_t)uy;
    e->bx = (int8_t)-uy; e->by = (int8_t)ux;
    if (e->by < 0 || (e->by == 0 && e->bx < 0)) { e->bx = (int8_t)-e->bx; e->by = (int8_t)-e->by; }
    e->ox = (int16_t)ox; e->oy = (int16_t)oy;
    e->crank_r = (int16_t)crank_r; e->rod_len = (int16_t)rod_len; e->wheel_r = (int16_t)wheel_r;
    e->theta = e->prev_theta = theta0;
    e->pin_x = e->prev_pin_x = (int16_t)pin_x;
    e->pin_y = e->prev_pin_y = (int16_t)pin_y;
    e->pist_n = (int16_t)pist_n;
    for (i = 0; i < pist_n; i++) {
        int a, b;
        e->pdx[i] = pdx[i]; e->pdy[i] = pdy[i];
        a = pdx[i] * ux + pdy[i] * uy;
        b = pdx[i] * e->bx + pdy[i] * e->by;
        if (a < amin) amin = a;
        if (a > amax) amax = a;
        if (b < bmin) bmin = b;
        if (b > bmax) bmax = b;
    }
    if (pist_n == 0)
        return NULL;
    { int ca = (amin + amax) / 2, cb = (bmin + bmax) / 2;
      e->hcx = (int16_t)(ux * ca + e->bx * cb);
      e->hcy = (int16_t)(uy * ca + e->by * cb); }
    e->back_n = 0;
    for (i = bmin; i <= bmax && e->back_n < 64; i++) {
        int aa = amin - 1;
        e->bdx[e->back_n] = (int16_t)(ux * aa + e->bx * i);
        e->bdy[e->back_n] = (int16_t)(uy * aa + e->by * i);
        e->back_n++;
    }
    e->front_n = 0;
    for (i = bmin; i <= bmax && e->front_n < 64; i++) {
        int aa = amax + 1;
        e->fdx[e->front_n] = (int16_t)(ux * aa + e->bx * i);
        e->fdy[e->front_n] = (int16_t)(uy * aa + e->by * i);
        e->front_n++;
    }
    /* маховик: кольцо + 4 спицы (спица по +a - кривошип, палец на ней) */
    e->wheel_n = 0;
    { int lx, ly, t, R = wheel_r;
      for (ly = -R; ly <= R; ly++)
          for (lx = -R; lx <= R; lx++) {
              int d2 = lx * lx + ly * ly;
              if (d2 >= (R - 1) * (R - 1) && d2 <= R * R && e->wheel_n < ENG_WHEEL_MAX) {
                  e->wdx[e->wheel_n] = (int16_t)lx; e->wdy[e->wheel_n] = (int16_t)ly; e->wheel_n++;
              }
          }
      for (t = 2; t < R; t++) {
          static const int8_t sp[4][2] = { {1,0}, {-1,0}, {0,1}, {0,-1} };
          int k;
          for (k = 0; k < 4; k++) {
              int px2 = sp[k][0] * t, py2 = sp[k][1] * t, dup = 0, j;
              for (j = 0; j < e->wheel_n; j++)
                  if (e->wdx[j] == px2 && e->wdy[j] == py2) { dup = 1; break; }
              if (!dup && e->wheel_n < ENG_WHEEL_MAX) {
                  e->wdx[e->wheel_n] = (int16_t)px2; e->wdy[e->wheel_n] = (int16_t)py2; e->wheel_n++;
              }
          }
      } }
    /* v38: инерция маховика пропорциональна его массе (числу клеток METL):
     * тяжёлое колесо раскручивается медленнее и ровнее держит обороты. */
    e->inertia = 1.0f + 0.006f * (float)e->wheel_n;
    /* стойка коленвала (не вращается) + ступица */
    { int d, w;
      for (d = 1; d <= frame_len; d++)
          for (w = -1; w <= 1; w++) {
              int x, y;
              eng_world_at(e, w, d, &x, &y);
              eng_place_cell(x, y, PT_BRCK, 1);
          }
      for (d = frame_len + 1; d <= frame_len + 2; d++)
          for (w = -6; w <= 6; w++) {
              int x, y;
              eng_world_at(e, w, d, &x, &y);
              eng_place_cell(x, y, PT_BRCK, 1);
          } }
    if (in_bounds(ox, oy)) {
        set_cell(ox, oy, PT_DMND);
        cells[oy][ox].update_frame = frame_id;
    }
    /* цилиндр вокруг хода поршня (пресет) */
    if (draw_cyl) {
        float pmin = 1e9f, pmax = -1e9f;
        int s;
        for (s = 0; s < 72; s++) {
            float v = eng_pin_a(e, 6.2831853f * s / 72.0f);
            if (v < pmin) pmin = v;
            if (v > pmax) pmax = v;
        }
        { int a_head_min = (int)(pmin >= 0 ? pmin : pmin - 0.99f) + amin;
          int a_head_max = (int)(pmax >= 0 ? pmax + 0.99f : pmax) + amax;
          int c1a0 = a_head_min - 6, c1a1 = a_head_min - 1;
          int c2a0 = a_head_max + 1, c2a1 = a_head_max + 6;
          int bb0 = bmin - 4, bb1 = bmax + 4;
          int a, b, hole_half = (bmax - bmin) / 2 - 1;
          if (hole_half < 1) hole_half = 1;
          for (a = c1a0; a <= c1a1; a++)
              for (b = bb0; b <= bb1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_place_cell(x, y, PT_METL, 1); }
          for (a = c2a0; a <= c2a1; a++)
              for (b = bb0; b <= bb1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_place_cell(x, y, PT_METL, 1); }
          for (a = c1a0; a <= c2a1; a++) {
              for (b = bb0; b <= bmin - 1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_place_cell(x, y, PT_METL, 1); }
              for (b = bmax + 1; b <= bb1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_place_cell(x, y, PT_METL, 1); }
          }
          /* паровое отверстие в задней крышке и прорезь штока в передней */
          for (a = c1a0; a <= c1a1; a++)
              for (b = -hole_half; b <= hole_half; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_erase_cell(x, y); }
          for (a = c2a0; a <= c2a1; a++)
              for (b = -1; b <= 1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_erase_cell(x, y); }
          /* патрубок пара сверху задней крышки (горизонтальных двигателей) */
          if (inlet_to_y >= 0 && uy == 0) {
              int ac = (c1a0 + c1a1) / 2, d;
              for (a = ac - 1; a <= ac + 1; a++)
                  for (b = bb0; b <= -hole_half - 1; b++) { int x, y; eng_world_at(e, a, b, &x, &y); eng_erase_cell(x, y); }
              for (d = 1; d < 400; d++) {
                  int b = bb0 - d, x1, y1, x2, y2, x3, y3;
                  eng_world_at(e, ac - 2, b, &x1, &y1);
                  eng_world_at(e, ac + 2, b, &x2, &y2);
                  eng_world_at(e, ac, b, &x3, &y3);
                  if (y1 <= inlet_to_y)
                      break;
                  eng_place_cell(x1, y1, PT_METL, 1);
                  eng_place_cell(x2, y2, PT_METL, 1);
                  if (eng_is_gaslike((mat_id_t)cells[y3][x3].type))
                      eng_erase_cell(x3, y3);
              }
          } }
    }
    /* поршень+шток, маховик, шатун на начальном угле */
    for (i = 0; i < pist_n; i++)
        eng_place_piston_cell(pin_x + pdx[i], pin_y + pdy[i]);
    eng_draw_wheel(e, theta0);
    { int cpx, cpy; eng_crankpin_world(e, theta0, &cpx, &cpy); eng_draw_rod(e, pin_x, pin_y, cpx, cpy); }
    e->active = 1;
    return e;
}

/* Фабрика пресетов: прямоугольный поршень piston_w x piston_h + шток. */
static int engine_build_preset(int ox, int oy, int ux, int uy,
                               int crank_r, int rod_len, int wheel_r, float theta0,
                               int piston_h, int piston_w, int shaft_len,
                               int frame_len, int inlet_to_y)
{
    int16_t dx[ENG_PISTON_MAX], dy[ENG_PISTON_MAX];
    int n = 0, a, b, bx = -uy, by = ux;
    float pb, pa, d, A;
    int pin_x, pin_y, bmin;
    if (by < 0 || (by == 0 && bx < 0)) { bx = -bx; by = -by; }
    pb = crank_r * sinf(theta0); pa = crank_r * cosf(theta0);
    d = (float)rod_len * rod_len - pb * pb;
    if (d < 0) d = 0;
    A = pa - sqrtf(d);
    pin_x = eng_round(ox + ux * A);
    pin_y = eng_round(oy + uy * A);
    bmin = -(piston_h - 1) / 2;
    for (a = -(shaft_len + piston_w - 1); a <= -shaft_len && n < ENG_PISTON_MAX; a++)
        for (b = bmin; b < bmin + piston_h && n < ENG_PISTON_MAX; b++) {
            dx[n] = (int16_t)(ux * a + bx * b); dy[n] = (int16_t)(uy * a + by * b); n++;
        }
    for (a = -(shaft_len - 1); a <= 0 && n < ENG_PISTON_MAX; a++) {
        dx[n] = (int16_t)(ux * a); dy[n] = (int16_t)(uy * a); n++;
    }
    return engine_create(ox, oy, ux, uy, crank_r, rod_len, wheel_r, theta0,
                         dx, dy, n, pin_x, pin_y, frame_len, 1, inlet_to_y) != NULL;
}

/* --- v37: четырёхтактная механика на инстансах двигателей ---
 * Фаза цикла phi=(theta_tot+ph_off) mod 4pi: [0,pi) впуск (открыт
 * впускной клапан), [pi,2pi) сжатие, [2pi,3pi) рабочий ход (искра у
 * 2pi-0.25), [3pi,4pi) выпуск (открыт выпускной клапан).
 * Клапан: диск 4 клетки + шток + тарелка; подъём до 3 клеток.
 * Форма общая у обоих клапанов, якорь - центр диска (штифт штока). */
static const int8_t eng_valve_off[13][2] = {
    { -2, 0 }, { -1, 0 }, { 0, 0 }, { 1, 0 },
    { 0, -1 }, { 0, -2 }, { 0, -3 }, { 0, -4 }, { 0, -5 }, { 0, -6 },
    { -1, -7 }, { 0, -7 }, { 1, -7 }
};

static float eng_phi(const engine_t *e)
{
    float p = e->theta_tot + e->ph_off;
    while (p >= 12.5663706f) p -= 12.5663706f;
    while (p < 0) p += 12.5663706f;
    return p;
}

static int eng_valve_lift(float phi, int exhaust)
{
    float x;
    int l;
    if (!exhaust) {
        if (phi >= 3.14159265f) return 0;
        x = sinf(phi);
    } else {
        if (phi < 9.42477796f) return 0;
        x = sinf(phi - 9.42477796f);
    }
    l = (int)(x * 3.0f + 0.5f);
    return l < 0 ? 0 : (l > 3 ? 3 : l);
}

static void eng_draw_valves(engine_t *e)
{
    float phi;
    int v, s;
    if (!e->has_valves)
        return;
    phi = eng_phi(e);
    for (v = 0; v < 2; v++) {
        int lift = eng_valve_lift(phi, v == 1);
        if (e->vlast[v] == lift)
            continue;
        if (e->vlast[v] >= 0)
            for (s = 0; s < 13; s++)
                eng_clear_cell(e->vax[v] + eng_valve_off[s][0],
                               e->vay[v] + eng_valve_off[s][1] - e->vlast[v], PT_METL);
        for (s = 0; s < 13; s++)
            eng_place_cell(e->vax[v] + eng_valve_off[s][0],
                           e->vay[v] + eng_valve_off[s][1] - lift, PT_METL, 1);
        e->vlast[v] = (int8_t)lift;
    }
}

/* Настройка вертикального цилиндра под 4-тактный цикл: головка с двумя
 * портами и горловинами, клапаны, свеча, заряд H2/O2 в камере. */
static void engine_setup_4stroke(int ox, int oy, float ph_off, int group,
                                 int shaft_len, int piston_w)
{
    engine_t *e = NULL;
    int i, x, y, px, py, amin_p, y_hb, y_ht;
    for (i = 0; i < ENG_MAX; i++)
        if (engines[i].active && engines[i].ox == ox && engines[i].oy == oy) { e = &engines[i]; break; }
    if (!e)
        return;
    amin_p = -(shaft_len + piston_w - 1);
    y_hb = oy + (-e->crank_r - e->rod_len + amin_p) - 1; /* нижний ряд головки */
    y_ht = y_hb - 5;                                       /* верхний ряд */
    preset_rect(ox - 10, y_ht, ox + 10, y_hb, PT_METL);
    preset_rect(ox - 7, y_ht, ox - 2, y_hb - 2, PT_NONE);  /* впускная полость */
    preset_rect(ox - 5, y_hb - 1, ox - 4, y_hb, PT_NONE);  /* впускная горловина */
    preset_rect(ox + 2, y_ht, ox + 7, y_hb - 2, PT_NONE);  /* выпускная полость */
    preset_rect(ox + 4, y_hb - 1, ox + 5, y_hb, PT_NONE);  /* выпускная горловина */
    preset_rect(ox + 8, y_hb - 3, ox + 10, y_hb - 1, PT_NONE); /* выход в стояк */
    /* свеча: керамическая втулка и провод пробуриваются в preset_4cyl
     * при постройке канала над головкой; без втулки искра бежит по
     * металлу к полостям и стояку и подожжёт их */
    e->plug_x = (int16_t)ox; e->plug_y = (int16_t)(y_hb + 1);
    /* клапаны: диск в полости над горловиной, шток сквозь головку */
    e->vax[0] = (int16_t)(ox - 4); e->vay[0] = (int16_t)(y_hb - 2);
    e->vax[1] = (int16_t)(ox + 5); e->vay[1] = (int16_t)(y_hb - 2);
    e->vlast[0] = e->vlast[1] = -1;
    e->has_valves = 1;
    /* пружинные гнёзда только у выпускного штока: у впускного ряд
     * над головкой - единственный путь заряда, клетки там - пробка */
    preset_rect(ox + 4, y_ht - 1, ox + 4, y_ht - 1, PT_METL);
    preset_rect(ox + 6, y_ht - 1, ox + 6, y_ht - 1, PT_METL);
    e->ph_off = ph_off; e->group = (int8_t)group;
    e->theta_tot = e->theta; e->prev_phi = eng_phi(e);
    eng_draw_valves(e);
    /* заряд в камере сгорания: столбики H2/O2 между головкой и поршнем */
    eng_pin_world(e, e->theta, &px, &py);
    { int face_y = py + amin_p;
      for (x = ox - 6; x <= ox + 6; x++)
          for (y = y_hb + 1; y < face_y; y++) {
              mat_id_t t = (mat_id_t)cells[y][x].type;
              if (t == PT_NONE || eng_is_gaslike(t))
                  preset_rect(x, y, x, y, (x & 1) ? PT_H2 : PT_O2);
          } }
}

/* v37: ИНЛАЙН-4 - четыре вертикальных цилиндра на общем коленчатом валу
 * (фазы кривошипов 0/180/180/0, порядок зажигания 1-3-4-2), маховик
 * 36 на заднем конце, карбюратор с поплавковой камерой и широкий
 * впускной коллектор от бака H2/O2, выпускные рукава у каждого
 * цилиндра, генератор на переднем конце вала. */
static void preset_4cyl(void)
{
    static const int oxs[4] = { 210, 370, 530, 690 };
    /* ВМТ при угле pi; фазы цикла ph_off дают вспышки 1-3-4-2 через pi */
    static const float th0[4] = { 0.0f, 3.14159265f, 3.14159265f, 0.0f };
    static const float phoff[4] = { 3.14159265f, 3.14159265f, 9.42477796f, 9.42477796f };
    static const int wr[4] = { 16, 16, 16, 36 };
    int i, x, y;
    preset_ground();
    /* станина: полка, ноги, переборки картера, поддон */
    preset_rect(120, 420, 830, 428, PT_BRCK);
    preset_rect(140, 429, 152, 430, PT_BRCK);
    preset_rect(790, 429, 802, 430, PT_BRCK);
    preset_rect(180, 389, 202, 419, PT_BRCK);
    preset_rect(730, 389, 752, 419, PT_BRCK);
    preset_rect(288, 332, 294, 381, PT_BRCK);
    preset_rect(448, 332, 454, 381, PT_BRCK);
    preset_rect(608, 332, 614, 381, PT_BRCK);
    preset_rect(170, 382, 730, 388, PT_BRCK);
    /* четыре цилиндра (ось коленвала oy=350, поршень вверх) */
    for (i = 0; i < 4; i++) {
        engine_build_preset(oxs[i], 350, 0, 1, 10, 34, wr[i], th0[i], 13, 6, 10, 0, -1);
        engine_setup_4stroke(oxs[i], 350, phoff[i], 1, 10, 6);
    }
    /* электростартер: коленвал сразу вращается, цилиндр 1 вспыхнет через
     * ~25 кадров на предзаряженной камере, дальше мотор самоподдерживается */
    for (i = 0; i < ENG_MAX; i++)
        if (engines[i].active && engines[i].group == 1)
            engines[i].omega = 0.02f;
    /* выпуск: от головки каждого цилиндра горизонтальный рукав и стояк вниз */
    for (i = 0; i < 4; i++) {
        int ox = oxs[i];
        preset_rect(ox + 8, 286, ox + 34, 286, PT_METL);
        preset_rect(ox + 8, 290, ox + 30, 290, PT_METL); /* устье стояка x+31..33 открыто */
        preset_rect(ox + 30, 291, ox + 30, 322, PT_METL);
        preset_rect(ox + 34, 291, ox + 34, 322, PT_METL);
    }
    /* впускной коллектор над головками: широкая горизонтальная труба,
     * газ течёт вдоль неё и падает на 1 клетку в полости головок
     * (вертикальные стояки газ вниз не пропускает - плавучесть вверх).
     * Короткие стояки от поддона к каждой головке взрывались: пламя
     * камеры доходило по цепочке горловина->полость->стояк. Стояки
     * цилиндров 2-4 от поддона питают коллектор через его дно в
     * стороне от впускных окон - пламя у окна гаснет раньше. */
    preset_rect(196, 277, 704, 277, PT_METL);
    preset_rect(196, 277, 197, 284, PT_METL);
    preset_rect(704, 277, 704, 284, PT_METL);
    preset_rect(196, 284, 704, 284, PT_METL);
    for (x = 198; x <= 703; x++)
        for (y = 278; y <= 283; y++) preset_rect(x, y, x, y, (x & 1) ? PT_H2 : PT_O2);
    for (i = 0; i < 4; i++) {
        int ox = oxs[i];
        preset_rect(ox - 7, 284, ox - 2, 284, PT_NONE); /* окно в полость */
        if (i > 0)
            preset_rect(ox - 34, 284, ox - 24, 284, PT_NONE); /* окно подачи стояка */
        /* керамическая втулка свечи сквозь коллектор и головку; провод
         * целиком керамический (искра создаётся логически у электрода):
         * металлический провод вёл искру в коллектор и грел втулку до
         * самовоспламенения газа у неё */
        preset_rect(ox - 1, 277, ox + 1, 290, PT_CRMC);
        preset_rect(ox, 290, ox, 291, PT_METL); /* кончик электрода */
    }
    /* поддонная галерея под станиной и стояки цилиндров 2-4 от неё
     * к окнам в дне коллектора (газ идёт вверх по плавучести) */
    for (x = 150; x <= 729; x++)
        for (y = 389; y <= 419; y++) preset_rect(x, y, x, y, (x & 1) ? PT_H2 : PT_O2);
    preset_rect(180, 389, 202, 407, PT_BRCK); /* нога станины, тоннель y408..419 под ней */
    for (i = 1; i < 4; i++) {
        int ox = oxs[i];
        preset_rect(ox - 35, 284, ox - 35, 388, PT_BRCK);
        preset_rect(ox - 23, 284, ox - 23, 388, PT_BRCK);
        for (x = ox - 34; x <= ox - 24; x++)
            for (y = 284; y <= 388; y++) preset_rect(x, y, x, y, (x & 1) ? PT_H2 : PT_O2);
    }
    /* карбюратор-стояк от бака к коллектору: газ идёт ВВЕРХ по плавучести
     * мимо вентури и дросселя, поплавковая камера сбоку */
    preset_rect(149, 284, 149, 429, PT_METL); /* стенки широкого стояка */
    preset_rect(185, 284, 185, 429, PT_METL);
    preset_rect(150, 278, 197, 278, PT_METL); /* крышка соединителя с коллектором */
    preset_rect(150, 279, 197, 284, PT_NONE); /* соединитель в коллектор */
    preset_rect(150, 285, 195, 296, PT_METL); /* тело под соединителем */
    preset_rect(186, 335, 203, 375, PT_METL); /* блок поплавковой камеры */
    preset_rect(189, 341, 200, 368, PT_NONE);
    preset_rect(190, 358, 199, 368, PT_DESL);
    preset_rect(192, 355, 196, 355, PT_METL); /* поплавок */
    preset_rect(186, 376, 203, 429, PT_BRCK); /* опора камеры */
    { int xx, yy; /* стояк и соединитель заполнены смесью H2/O2 */
      for (xx = 150; xx <= 184; xx++)
          for (yy = 284; yy <= 428; yy++) preset_rect(xx, yy, xx, yy, (xx & 1) ? PT_H2 : PT_O2);
      for (xx = 150; xx <= 197; xx++)
          for (yy = 279; yy <= 284; yy++) preset_rect(xx, yy, xx, yy, (xx & 1) ? PT_H2 : PT_O2); }
    preset_rect(150, 300, 154, 302, PT_METL); /* вентури слева */
    preset_rect(180, 300, 184, 302, PT_METL); /* вентури справа */
    preset_rect(150, 320, 165, 320, PT_METL); /* дроссель (щель x166..167) */
    preset_rect(168, 320, 184, 320, PT_METL);
    preset_rect(185, 408, 185, 419, PT_NONE); /* тоннель галереи в стенке стояка */
    for (y = 408; y <= 419; y++) preset_rect(185, y, 185, y, PT_H2);
    /* бак H2/O2 внизу слева: перегородка только вверху, общий смесительный
     * слой внизу, горловина у дна в стояк карбюратора (газ идёт вверх) */
    preset_rect(50, 330, 148, 335, PT_WL_WALL);
    preset_rect(50, 422, 148, 429, PT_WL_WALL);
    preset_rect(50, 330, 55, 429, PT_WL_WALL);
    preset_rect(143, 330, 148, 429, PT_WL_WALL);
    preset_rect(143, 390, 149, 421, PT_NONE); /* широкая горловина у дна в стояк */
    preset_rect(95, 336, 99, 380, PT_WL_WALL);
    preset_rect(56, 336, 94, 421, PT_H2);
    preset_rect(100, 336, 142, 421, PT_O2);
    { int x, y; /* смесительный слой у дна бака */
      for (x = 56; x <= 142; x++)
          for (y = 381; y <= 421; y++) preset_rect(x, y, x, y, (x & 1) ? PT_H2 : PT_O2); }
    /* свечные провода не нужны: искра создаётся у электрода логически,
     * а живой провод вёл бы её в стояк (см. втулку свечи) */
    /* генератор на переднем конце коленвала + лампа заряда */
    preset_rect(211, 350, 211, 350, PT_GENR);
    preset_rect(212, 350, 229, 350, PT_WIRE);
    preset_rect(230, 350, 230, 350, PT_LAMP);
}

static void engines_step(void)
{
    int i;
    for (i = 0; i < ENG_MAX; i++) {
        engine_t *e = &engines[i];
        int pvb = 0, pvf = 0, s, nx, ny, cpx, cpy;
        float dth = 0.01f, dxdth, torque = 0;
        if (!e->active)
            continue;
        if (!in_bounds(e->ox, e->oy) || (mat_id_t)cells[e->oy][e->ox].type != PT_DMND) { e->active = 0; continue; }
        { int alive = 0, t;
          for (t = 0; t < e->pist_n; t++) {
              int cx2 = e->pin_x + e->pdx[t], cy2 = e->pin_y + e->pdy[t];
              if (in_bounds(cx2, cy2) && (mat_id_t)cells[cy2][cx2].type == PT_PSTN) { alive = 1; break; }
          }
          if (!alive) { e->active = 0; continue; } }
        for (s = 0; s < e->back_n; s++) {
            int v = pv_at(e->pin_x + e->bdx[s], e->pin_y + e->bdy[s]);
            if (v > pvb) pvb = v;
        }
        for (s = 0; s < e->front_n; s++) {
            int v = pv_at(e->pin_x + e->fdx[s], e->pin_y + e->fdy[s]);
            if (v > pvf) pvf = v;
        }
        dxdth = (eng_pin_a(e, e->theta + dth) - eng_pin_a(e, e->theta - dth)) / (2 * dth);
        { int netp = pvb - pvf; /* v32: момент от перепада давления на поршне */
          if (netp >= 4 || netp <= -4) {
              /* v38: закон Ньютона для маховика - угловое ускорение = момент/инерция.
               * K удвоен (1.2e-5 вместо 6e-6), чтобы при типичной инерции ~2
               * установившиеся обороты не изменились. work>0 - имитация клапанов:
               * момент давит только когда давление совершает работу (рабочий ход),
               * на холостом пол-обороте колесо скользит по инерции. */
              float tq = (float)netp * dxdth * 1.2e-5f / e->inertia;
              float work = tq * e->omega;
              if (work > 0 || fabsf(e->omega) < 0.002f)
                  torque = tq;
          } }
        e->omega += torque - e->omega * 0.0015f; /* маховик инерционен: трение мало */
        /* v38: стартовый толчок только при РЕАЛЬНОМ перепаде давления
         * (|pvb-pvf|>=4): старое условие pvb>=4 || pvf>=4 дёргало мотор,
         * когда камеры с примерно равным давлением (момент нулевой), а
         * толчок 0.0025 не переживал холостой пол-оборота - маховик застревал.
         * 0.01 рад/кадр хватает, чтобы дойти до рабочего хода. */
        if (fabsf(pvb - pvf) >= 4 && fabsf(e->omega) < 0.0005f && fabsf(dxdth) < 0.1f) {
            float ns = pvb >= pvf ? 1.0f : -1.0f; /* толчок у мёртвой точки в сторону перепада */
            e->omega += 0.01f * ns;
            e->theta += 0.05f * ns;
            e->theta_tot += 0.05f * ns; /* v37: и в суммарный угол цикла */
        }
        if (e->omega > 0.22f) e->omega = 0.22f;
        if (e->omega < -0.22f) e->omega = -0.22f;
        /* v37: общий коленвал - двигатели группы держат одну omega;
         * суммарный угол для 4-тактных фаз; искра свечи по фазе цикла */
        if (e->group > 0) {
            float s = 0; int n = 0, j;
            for (j = 0; j < ENG_MAX; j++)
                if (engines[j].active && engines[j].group == e->group) { s += engines[j].omega; n++; }
            if (n) e->omega = s / (float)n;
            /* обороты ограничены: на 0.22 пламя не успевает умереть за
             * рабочий ход и уходит обратно во впуск - вспышка в баке */
            if (e->omega > 0.045f) e->omega = 0.045f;
            if (e->omega < -0.045f) e->omega = -0.045f;
        }
        e->theta_tot += e->omega;
        while (e->theta_tot >= 12.5663706f) e->theta_tot -= 12.5663706f;
        while (e->theta_tot < 0) e->theta_tot += 12.5663706f;
        if (e->plug_x >= 0) {
            float phi = eng_phi(e);
            const float ig = 5.0831853f; /* 2pi-1.2: ранняя искра, камера ещё глубокая */
            int fire = 0;
            if (e->spark_cd > 0) e->spark_cd--;
            if (e->omega > 0 && e->prev_phi < ig && phi >= ig)
                fire = 1; /* искра по фазе на ходу */
            else if (fabsf(e->omega) < 0.002f && phi >= ig && phi < ig + 0.8f && e->spark_cd == 0) {
                fire = 1; /* стартовая искра: иначе неподвижный мотор не завести */
                e->spark_cd = 60;
            }
            if (fire) {
                sim_cell_t *pc = &cells[e->plug_y][e->plug_x];
                set_cell(e->plug_x, e->plug_y, PT_SPRK);
                pc->life = 4; pc->ctype = PT_METL; pc->update_frame = 0;
                mark_active(e->plug_x, e->plug_y);
            }
            e->prev_phi = phi;
        }
        if (fabsf(e->omega) < 1e-6f)
            continue; /* стоим - клетки не перерисовываем */
        e->prev_theta = e->theta;
        e->theta += e->omega;
        if (e->theta > 6.2831853f) e->theta -= 6.2831853f;
        else if (e->theta < 0) e->theta += 6.2831853f;
        eng_pin_world(e, e->theta, &nx, &ny);
        for (s = 0; s < e->pist_n; s++) {
            int cx2 = e->prev_pin_x + e->pdx[s], cy2 = e->prev_pin_y + e->pdy[s];
            if (in_bounds(cx2, cy2) && (mat_id_t)cells[cy2][cx2].type == PT_PSTN)
                eng_clear_cell(cx2, cy2, PT_PSTN);
        }
        for (s = 0; s < e->rod_n; s++) {
            int cx2 = e->rax[s], cy2 = e->ray[s];
            if (in_bounds(cx2, cy2) && (mat_id_t)cells[cy2][cx2].type == PT_METL)
                eng_clear_cell(cx2, cy2, PT_METL);
        }
        eng_clear_wheel(e);
        eng_draw_wheel(e, e->theta);
        for (s = 0; s < e->pist_n; s++)
            eng_place_piston_cell(nx + e->pdx[s], ny + e->pdy[s]);
        eng_crankpin_world(e, e->theta, &cpx, &cpy);
        eng_draw_rod(e, nx, ny, cpx, cpy);
        eng_draw_valves(e); /* v37: клапаны по фазе цикла */
        e->pin_x = e->prev_pin_x = (int16_t)nx;
        e->pin_y = e->prev_pin_y = (int16_t)ny;
    }
}

/* --- Поршень v27: компонента PSTN любого размера едет целиком --- */
static int pst_hash_has(const int32_t *htab, int x, int y)
{
    uint32_t h = (((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u)) >> 20;
    h &= 4095;
    while (htab[h]) {
        if (htab[h] == ((x << 10) + y + 1))
            return 1;
        h = (h + 1) & 4095;
    }
    return 0;
}
static void pst_hash_add(int32_t *htab, int x, int y)
{
    uint32_t h = (((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u)) >> 20;
    h &= 4095;
    while (htab[h]) {
        if (htab[h] == ((x << 10) + y + 1))
            return;
        h = (h + 1) & 4095;
    }
    htab[h] = (x << 10) + y + 1;
}

/* Проверка жёсткого сдвига компоненты на (dx,dy): все клетки впереди -
 * пустые, свои или толкаемые с пустой клеткой за ними. Список толкаемых
 * возвращается в pushx/pushy. */
static int piston_move_feasible(const int16_t *cx, const int16_t *cy, int n,
                                const int32_t *htab, int dx, int dy,
                                int16_t *pushx, int16_t *pushy, int *pushn)
{
    int i, pn = 0;
    for (i = 0; i < n; i++) {
        int tx = cx[i] + dx, ty = cy[i] + dy;
        mat_id_t tt;
        int bx, by;
        if (pst_hash_has(htab, tx, ty))
            continue;
        if (!in_bounds(tx, ty))
            return 0;
        tt = (mat_id_t)cells[ty][tx].type;
        if (tt == PT_NONE)
            continue;
        if (!piston_pushable(tt))
            return 0;
        bx = tx + dx; by = ty + dy;
        if (!in_bounds(bx, by) || pst_hash_has(htab, bx, by) ||
            (mat_id_t)cells[by][bx].type != PT_NONE)
            return 0;
        pushx[pn] = (int16_t)tx; pushy[pn] = (int16_t)ty; pn++;
    }
    *pushn = pn;
    return 1;
}

static void piston_translate(int16_t *cx, int16_t *cy, int n, int dx, int dy,
                             const int16_t *pushx, const int16_t *pushy, int pushn)
{
    int16_t ord[1024];
    int i, j;
    for (i = 0; i < pushn; i++)
        shift_cell_into(pushx[i], pushy[i], pushx[i] + dx, pushy[i] + dy);
    for (i = 0; i < n; i++)
        ord[i] = (int16_t)i;
    for (i = 1; i < n; i++) { /* сортировка от головки к хвосту по проекции */
        int16_t oi = ord[i];
        int pi = cx[oi] * dx + cy[oi] * dy;
        for (j = i - 1; j >= 0 && cx[ord[j]] * dx + cy[ord[j]] * dy < pi; j--)
            ord[j + 1] = ord[j];
        ord[j + 1] = oi;
    }
    for (i = 0; i < n; i++)
        shift_cell_into(cx[ord[i]], cy[ord[i]], cx[ord[i]] + dx, cy[ord[i]] + dy);
}

/* Блок-поршень с паром сзади и свободным местом впереди сам получает
 * шатун и коленвал: стойка, маховик (радиус от размера поршня), шатун
 * от пальца на штоке. Нет места - остаёмся обычным жёстким поршнем. */
static int engine_autobuild(const int16_t *cx, const int16_t *cy, int n, int ux, int uy)
{
    int bx = -uy, by = ux, i, slot = 0;
    int amin = 1000000, amax = -1000000, bmin = 1000000, bmax = -1000000;
    int fx = cx[0], fy = cy[0], bc, H, crank_r, wheel_r, rod_len, shaft_len = 8;
    int da, pin_x, pin_y, ox, oy, frame_len, a, b;
    for (i = 0; i < ENG_MAX; i++)
        if (!engines[i].active) { slot = 1; break; }
    if (!slot)
        return 0;
    if (by < 0 || (by == 0 && bx < 0)) { bx = -bx; by = -by; }
    for (i = 0; i < n; i++) {
        int a2 = cx[i] * ux + cy[i] * uy;
        int b2 = cx[i] * bx + cy[i] * by;
        if (a2 < amin) amin = a2;
        if (a2 > amax) amax = a2;
        if (b2 < bmin) bmin = b2;
        if (b2 > bmax) bmax = b2;
    }
    bc = (bmin + bmax) / 2;
    { int bestd = 1000000;
      for (i = 0; i < n; i++) {
          int a2 = cx[i] * ux + cy[i] * uy;
          int b2 = cx[i] * bx + cy[i] * by;
          int d = b2 > bc ? b2 - bc : bc - b2;
          if (a2 == amax && d < bestd) { bestd = d; fx = cx[i]; fy = cy[i]; } } }
    H = bmax - bmin + 1;
    crank_r = H / 2 + 3;
    if (crank_r < 6) crank_r = 6;
    if (crank_r > 26) crank_r = 26;
    wheel_r = crank_r + 12;
    if (wheel_r > 44) wheel_r = 44;
    if (wheel_r <= crank_r) wheel_r = crank_r + 6;
    rod_len = wheel_r + crank_r + 14;
    da = (int)sqrtf((float)(rod_len * rod_len - crank_r * crank_r));
    if (da < 1) da = 1;
    pin_x = fx + ux * shaft_len;
    pin_y = fy + uy * shaft_len;
    ox = pin_x + ux * da;
    oy = pin_y + uy * da;
    /* маховик уменьшаем по свободному месту вокруг ступицы поперёк оси:
     * у пола он просто будет меньше, а не откажет */
    { int d;
      for (d = 1; d < 90; d++) {
          int x1 = ox + bx * d, y1 = oy + by * d;
          int x2 = ox - bx * d, y2 = oy - by * d;
          mat_id_t t1, t2;
          if (!in_bounds(x1, y1) || !in_bounds(x2, y2)) break;
          t1 = (mat_id_t)cells[y1][x1].type;
          t2 = (mat_id_t)cells[y2][x2].type;
          if ((t1 != PT_NONE && !eng_is_gaslike(t1) && !is_liquid_type(t1)) ||
              (t2 != PT_NONE && !eng_is_gaslike(t2) && !is_liquid_type(t2))) break;
      }
      if (d - 2 < wheel_r) {
          wheel_r = d - 2;
          if (wheel_r < crank_r + 3) wheel_r = crank_r + 3;
          if (wheel_r > 44) wheel_r = 44;
          rod_len = wheel_r + crank_r + 14;
          da = (int)sqrtf((float)(rod_len * rod_len - crank_r * crank_r));
          if (da < 1) da = 1;
          ox = pin_x + ux * da;
          oy = pin_y + uy * da;
      } }
    frame_len = wheel_r + 8;
    /* ход поршня на всём обороте должен быть свободен
     * (жидкости и газы поршень вытесняет сам) */
    { int s2, ii, okp = 1;
      for (s2 = 0; s2 < 16 && okp; s2++) {
          float th = 6.2831853f * (float)s2 / 16.0f;
          float pb2 = crank_r * sinf(th);
          float pa2 = crank_r * cosf(th);
          float dd = (float)rod_len * (float)rod_len - pb2 * pb2;
          float A = pa2 - sqrtf(dd > 0 ? dd : 0);
          int px2 = eng_round(ox + ux * A), py2 = eng_round(oy + uy * A);
          for (ii = 0; ii < n && okp; ii++) {
              int wx2 = px2 + (cx[ii] - pin_x), wy2 = py2 + (cy[ii] - pin_y);
              mat_id_t t;
              if (!in_bounds(wx2, wy2)) { okp = 0; break; }
              t = (mat_id_t)cells[wy2][wx2].type;
              if (t != PT_NONE && t != PT_PSTN && !eng_is_gaslike(t) && !is_liquid_type(t))
                  okp = 0;
          }
          { int jj;
            for (jj = 1; jj <= shaft_len && okp; jj++) {
                int wx2 = px2 + (fx + ux * jj - pin_x), wy2 = py2 + (fy + uy * jj - pin_y);
                mat_id_t t;
                if (!in_bounds(wx2, wy2)) { okp = 0; break; }
                t = (mat_id_t)cells[wy2][wx2].type;
                if (t != PT_NONE && t != PT_PSTN && !eng_is_gaslike(t) && !is_liquid_type(t))
                    okp = 0;
            } } }
      if (!okp)
          return 0; }
    /* маховик, почти целиком залитый в твёрдое, собирать не стоит */
    { int lx, ly, tot = 0, solid = 0;
      for (ly = -wheel_r; ly <= wheel_r; ly++)
          for (lx = -wheel_r; lx <= wheel_r; lx++) {
              int d2 = lx * lx + ly * ly;
              int wx2, wy2;
              mat_id_t t;
              if (d2 < (wheel_r - 1) * (wheel_r - 1) || d2 > wheel_r * wheel_r)
                  continue;
              wx2 = ox + ux * lx + bx * ly;
              wy2 = oy + uy * lx + by * ly;
              tot++;
              if (!in_bounds(wx2, wy2)) { solid++; continue; }
              t = (mat_id_t)cells[wy2][wx2].type;
              if (t != PT_NONE && !eng_is_gaslike(t) && !is_liquid_type(t))
                  solid++;
          }
      if (tot > 0 && solid * 5 > tot * 3)
          return 0; }
    { int16_t dx[ENG_PISTON_MAX], dy[ENG_PISTON_MAX];
      int m = 0, d;
      for (i = 0; i < n && m < ENG_PISTON_MAX; i++) {
          dx[m] = (int16_t)(cx[i] - pin_x); dy[m] = (int16_t)(cy[i] - pin_y); m++;
      }
      for (d = 1; d <= shaft_len && m < ENG_PISTON_MAX; d++) {
          dx[m] = (int16_t)(fx + ux * d - pin_x); dy[m] = (int16_t)(fy + uy * d - pin_y); m++;
      }
      if (m >= ENG_PISTON_MAX)
          return 0;
      return engine_create(ox, oy, ux, uy, crank_r, rod_len, wheel_r, -1.5707963f,
                           dx, dy, m, pin_x, pin_y, frame_len, 0, -1) != NULL; }
}

static void update_piston(int x, int y)
{
    /* Поршень любого размера: связная компонента PSTN едет целиком.
     * pv сзади грани по направлению >=12 - выдвижение, <=-12 - втягивание.
     * Блок-поршень с местом впереди получает шатун+коленвал сам.
     * Одиночная клетка - старое поведение: шток растёт назад. */
    static const int dirs[4][2] = { {0,-1}, {1,0}, {0,1}, {-1,0} };
    enum { MAXC = 1024 };
    int32_t htab[4096];
    int16_t cx[MAXC], cy[MAXC], pushx[MAXC], pushy[MAXC];
    int n = 0, qh = 0, overflow = 0, i, k;
    int minx = x, maxx = x, miny = y, maxy = y;
    int score[4];
    if ((mat_id_t)cells[y][x].type != PT_PSTN)
        return;
    memset(htab, 0, sizeof(htab));
    cx[n] = (int16_t)x; cy[n] = (int16_t)y; n++;
    pst_hash_add(htab, x, y);
    while (qh < n && !overflow) {
        int px = cx[qh], py = cy[qh];
        qh++;
        for (k = 0; k < 4; k++) {
            int nx = px + dirs[k][0], ny = py + dirs[k][1];
            if (!in_bounds(nx, ny) || (mat_id_t)cells[ny][nx].type != PT_PSTN ||
                pst_hash_has(htab, nx, ny))
                continue;
            if (n >= MAXC) { overflow = 1; break; }
            cx[n] = (int16_t)nx; cy[n] = (int16_t)ny; n++;
            pst_hash_add(htab, nx, ny);
        }
    }
    for (i = 0; i < n; i++) {
        cells[cy[i]][cx[i]].update_frame = frame_id;
        if (cx[i] < minx) minx = cx[i];
        if (cx[i] > maxx) maxx = cx[i];
        if (cy[i] < miny) miny = cy[i];
        if (cy[i] > maxy) maxy = cy[i];
    }
    if (overflow)
        return; /* гигантский поршень в этом кадре не двигаем */
    { int ei; /* клетки собранного двигателя ведёт только engines_step */
      for (ei = 0; ei < ENG_MAX; ei++) {
          engine_t *e = &engines[ei];
          int t;
          if (!e->active)
              continue;
          for (t = 0; t < e->pist_n; t++) {
              int wx2 = e->pin_x + e->pdx[t], wy2 = e->pin_y + e->pdy[t];
              if (in_bounds(wx2, wy2) && pst_hash_has(htab, wx2, wy2))
                  return;
          }
      } }
    if (n == 1) {
        int bestk = -1, bestscore = -1;
        for (k = 0; k < 4; k++) {
            int cpv = pv_at(x - dirs[k][0], y - dirs[k][1]);
            if (cpv >= 12 && cpv > bestscore) { bestscore = cpv; bestk = k; }
        }
        if (bestk >= 0) {
            int bx2 = x - dirs[bestk][0], by2 = y - dirs[bestk][1];
            if (in_bounds(bx2, by2) && (mat_id_t)cells[by2][bx2].type == PT_NONE) {
                set_cell(bx2, by2, PT_PSTN);
                cells[by2][bx2].update_frame = frame_id;
            }
        }
        return;
    }
    for (k = 0; k < 4; k++) {
        int dx = dirs[k][0], dy = dirs[k][1], best = -32768, t;
        if (dx == 1)      for (t = miny; t <= maxy; t++) { int v = pv_at(minx - 1, t); if (v > best) best = v; }
        else if (dx == -1) for (t = miny; t <= maxy; t++) { int v = pv_at(maxx + 1, t); if (v > best) best = v; }
        else if (dy == 1)  for (t = minx; t <= maxx; t++) { int v = pv_at(t, miny - 1); if (v > best) best = v; }
        else               for (t = minx; t <= maxx; t++) { int v = pv_at(t, maxy + 1); if (v > best) best = v; }
        score[k] = best;
    }
    /* тонкий шток едет только вдоль своей оси (как раньше); блок - по pv */
    { int allow[4] = {1, 1, 1, 1};
      int bw = maxx - minx + 1, bh = maxy - miny + 1;
      if (bh >= 2 * bw) { allow[1] = allow[3] = 0; }
      else if (bw >= 2 * bh) { allow[0] = allow[2] = 0; }
    /* выдвижение: направления по убыванию pv сзади */
      int fluids[4] = {0, 0, 0, 0};
      { int fk, t2;
        for (fk = 0; fk < 4; fk++) {
            int dx = dirs[fk][0], dy = dirs[fk][1];
            int span = dx != 0 ? bh : bw;
            for (t2 = 0; t2 < span; t2++) {
                int fx2, fy2;
                mat_id_t tt;
                if (dx == 1)       { fx2 = minx - 1; fy2 = miny + t2; }
                else if (dx == -1) { fx2 = maxx + 1; fy2 = miny + t2; }
                else if (dy == 1)  { fx2 = minx + t2; fy2 = miny - 1; }
                else               { fx2 = minx + t2; fy2 = maxy + 1; }
                if (!in_bounds(fx2, fy2))
                    continue;
                tt = (mat_id_t)cells[fy2][fx2].type;
                if (eng_is_gaslike(tt) || is_liquid_type(tt))
                    fluids[fk]++;
            }
        } }
    { int order[4] = {0, 1, 2, 3}, oi, oj, build_tried = 0;
      for (oi = 1; oi < 4; oi++)
          for (oj = oi - 1; oj >= 0 && score[order[oj]] < score[order[oj + 1]]; oj--) {
              int tmp = order[oj]; order[oj] = order[oj + 1]; order[oj + 1] = tmp;
          }
      for (oi = 0; oi < 4; oi++) {
          int dx, dy, pushn = 0, w, h;
          k = order[oi];
          if (!allow[k])
              continue;
          if (score[k] < 12)
              break;
          dx = dirs[k][0]; dy = dirs[k][1];
          w = maxx - minx + 1; h = maxy - miny + 1;
          /* коленвал - только в главном направлении (где pv больше всего):
           * случайное pv>=4 сбоку не должно собирать мотор вбок */
          /* за гранью поршня физически должен быть пар/жидкость:
           * призрачное pv от диффузии сбоку ни мотор не собирает,
           * ни поршень вбок не уводит */
          if (fluids[k] * 2 < (dx != 0 ? h : w))
              continue;
          if (!build_tried && (dx != 0 ? h : w) >= 3 && (dx != 0 ? w : h) >= 2) {
              build_tried = 1;
              if (engine_autobuild(cx, cy, n, dx, dy))
                  return; /* коленвал построен, дальше ведёт engines_step */
          }
          if (!piston_move_feasible(cx, cy, n, htab, dx, dy, pushx, pushy, &pushn))
              continue;
          piston_translate(cx, cy, n, dx, dy, pushx, pushy, pushn);
          return;
      }
      /* втягивание: вакуум сзади тянет поршень обратно */
      for (oi = 3; oi >= 0; oi--) {
          int dx, dy, pushn = 0;
          k = order[oi];
          if (!allow[k] || score[k] > -12)
              continue;
          dx = -dirs[k][0]; dy = -dirs[k][1];
          if (!piston_move_feasible(cx, cy, n, htab, dx, dy, pushx, pushy, &pushn))
              continue;
          piston_translate(cx, cy, n, dx, dy, pushx, pushy, pushn);
          return;
      } } }
}


/* --- GOL и беспроводная связь: отдельные проходы --- */
typedef struct { uint16_t stay, born; uint8_t states; } gol_rule_t;
static const gol_rule_t gol_rules[24] = {
    { 0x00C, 0x008, 2 },
    { 0x00C, 0x048, 2 },
    { 0x0F0, 0x038, 2 },
    { 0x026, 0x048, 2 },
    { 0x1D8, 0x1C8, 2 },
    { 0x12A, 0x0A8, 2 },
    { 0x034, 0x148, 2 },
    { 0x10C, 0x0A8, 2 },
    { 0x1E0, 0x1E8, 2 },
    { 0x018, 0x018, 2 },
    { 0x020, 0x038, 2 },
    { 0x1EC, 0x1C8, 2 },
    { 0x000, 0x004, 2 },
    { 0x03E, 0x008, 2 },
    { 0x1EC, 0x188, 2 },
    { 0x03C, 0x1F0, 2 },
    { 0x002, 0x002, 2 },
    { 0x0AA, 0x0AA, 2 },
    { 0x1E1, 0x138, 2 },
    { 0x138, 0x088, 4 },
    { 0x016, 0x008, 3 },
    { 0x078, 0x184, 6 },
    { 0x006, 0x018, 3 },
    { 0x040, 0x054, 3 }
};
static const int8_t d8dirs[8][2] = { {0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1} };
#define WIFI_CHANNELS 1024
static uint8_t wireless_cur[WIFI_CHANNELS], wireless_next[WIFI_CHANNELS];
static void wireless_rotate(void)
{
    memcpy(wireless_cur, wireless_next, sizeof(wireless_cur));
    memset(wireless_next, 0, sizeof(wireless_next));
}
static void pv_add_at(int x, int y, int d)
{
    int nv = pv_at(x, y) + d;
    if (nv > 3000) nv = 3000;
    if (nv < -3000) nv = -3000;
    pv_grid[y >> 2][x >> 2] = (int16_t)nv;
    pv_mark(y);
}
static int gol_count_neighbors(int x, int y, int ri)
{
    int n = 0, k;
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (!in_bounds(nx, ny))
            continue;
        if (gol_idx_cell(&cells[ny][nx]) == ri)
            n++;
    }
    return n;
}
static void gol_step(void)
{
    int pass, ty, tx;
    if (gol_count <= 0)
        return;
    { int tyy, txx;
      for (tyy = 0; tyy < TILE_ROWS; tyy++)
          for (txx = 0; txx < TILE_COLS; txx++)
              if (gol_tile_next[tyy][txx])
                  gol_tile_cur[tyy][txx] = 1;
      memset(gol_tile_next, 0, sizeof(gol_tile_next)); }
    for (pass = 0; pass < 2; pass++) {
        for (ty = 0; ty < TILE_ROWS; ty++) {
            int y0 = ty << TILE_SHIFT;
            int y, xi;
            for (tx = 0; tx < TILE_COLS; tx++) {
                int x0;
                if (!gol_tile_cur[ty][tx])
                    continue;
                tile_dirty[ty] = 1;
                x0 = tx << TILE_SHIFT;
                for (y = y0; y < y0 + (1 << TILE_SHIFT); y++) {
                    for (xi = 0; xi < (1 << TILE_SHIFT); xi++) {
                        int x = x0 + xi;
                        sim_cell_t *c = &cells[y][x];
                        int ri = gol_idx_cell(c);
                        if (pass == 0) {
                            if (ri >= 0) {
                                int n;
                                if (c->life > 0) {
                                    gol_out[y][x] = 4;
                                    continue;
                                }
                                n = gol_count_neighbors(x, y, ri);
                                if (gol_rules[ri].stay & (1u << n))
                                    gol_out[y][x] = 0;
                                else if (gol_rules[ri].states > 2)
                                    gol_out[y][x] = 3;
                                else
                                    gol_out[y][x] = 1;
                            } else if (c->type == PT_NONE) {
                                int k;
                                for (k = 0; k < 8; k++) {
                                    int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
                                    int nri;
                                    if (!in_bounds(nx, ny))
                                        continue;
                                    nri = gol_idx_cell(&cells[ny][nx]);
                                    if (nri >= 0) {
                                        gol_cand[y][x] = (int8_t)(nri + 1);
                                        break;
                                    }
                                }
                            }
                        } else if (ri < 0 && c->type == PT_NONE && gol_cand[y][x]) {
                            int cri = gol_cand[y][x] - 1;
                            int n = gol_count_neighbors(x, y, cri);
                            if (gol_rules[cri].born & (1u << n))
                                gol_out[y][x] = 2;
                        }
                    }
                }
            }
        }
    }
    for (ty = 0; ty < TILE_ROWS; ty++) {
        int y0 = ty << TILE_SHIFT;
        int y, xi;
        for (tx = 0; tx < TILE_COLS; tx++) {
            int x0;
            if (!gol_tile_cur[ty][tx])
                continue;
            x0 = tx << TILE_SHIFT;
            for (y = y0; y < y0 + (1 << TILE_SHIFT); y++) {
                for (xi = 0; xi < (1 << TILE_SHIFT); xi++) {
                    int x = x0 + xi;
                    int8_t out = gol_out[y][x];
                    int8_t cand = gol_cand[y][x];
                    int ri = gol_idx_cell(&cells[y][x]);
                    gol_out[y][x] = 0;
                    gol_cand[y][x] = 0;
                    if (out == 1) {
                        kill_cell(x, y);
                    } else if (out == 2 && cand > 0) {
                        set_cell(x, y, (mat_id_t)(PT_GOL_GOL + (cand - 1)));
                        gol_mark_tile(x, y);
                    } else if (out == 3 && ri >= 0) {
                        cells[y][x].life = (int16_t)(gol_rules[ri].states - 2);
                        gol_mark_tile(x, y);
                    } else if (out == 4 && ri >= 0) {
                        if (--cells[y][x].life <= 0)
                            kill_cell(x, y);
                        else
                            gol_mark_tile(x, y);
                    } else if (ri >= 0) {
                        gol_mark_tile(x, y);
                    }
                }
            }
        }
    }
    memcpy(gol_tile_cur, gol_tile_next, sizeof(gol_tile_cur));
    memset(gol_tile_next, 0, sizeof(gol_tile_next));
}

/* --- Растения (эталон PLNT/SEED/VINE/YEST, упрощённая программа фаз) --- */
static uint16_t plnt_pack(int tree, int phase, int dir, int lf)
{
    return (uint16_t)((tree & 1) | ((phase & 3) << 1) | ((dir & 7) << 3) | ((lf & 0xFF) << 6));
}
static void update_plnt(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int tp = temp_grid[y][x];
    int tree, phase, dir, lf, tx, ty;
    if (tp > 1000 || tp < -500 || pv_at(x, y) > 900) { /* слишком горячо/холодно: обратно в семечко */
        set_cell(x, y, PT_SEED);
        cells[y][x].ctype = 0;
        return;
    }
    if (tp > 700 || tp < 50) { mark_active(x, y); return; } /* роста нет вне 5..70C */
    if (rng_chance(9, 10)) { mark_active(x, y); return; }     /* эталон: 9/10 пропуск */
    tree = c->ctype & 1;
    phase = (c->ctype >> 1) & 3;
    dir = (c->ctype >> 3) & 7;
    lf = (c->ctype >> 6) & 0xFF;
    mark_active(x, y);
    /* эталон PLNT: после поглощения SMKE/CO2 жизнь убывает; на 2 - выделение O2 */
    if (c->life > 0) {
        if (--c->life == 2) {
            int k;
            for (k = 0; k < 8; k++) {
                tx = x + d8dirs[k][0]; ty = y + d8dirs[k][1];
                if (in_bounds(tx, ty) && cells[ty][tx].type == PT_NONE)
                    set_cell(tx, ty, PT_O2);
            }
            cells[y][x].life = 0;
        }
    }
    {   /* эталон PLNT (usual): реакции обычного растения; у нас - для любого
         * PLNT, т.к. рост деревом упрощён (иначе трава за кадр становится деревом) */
        int k, anyEmpty = 0;
        for (k = 0; k < 8; k++) {
            tx = x + d8dirs[k][0]; ty = y + d8dirs[k][1];
            if (in_bounds(tx, ty) && cells[ty][tx].type == PT_NONE)
                anyEmpty = 1;
        }
        for (k = 0; k < 8 && (mat_id_t)cells[y][x].type == PT_PLNT; k++) {
            mat_id_t nt;
            tx = x + d8dirs[k][0]; ty = y + d8dirs[k][1];
            if (!in_bounds(tx, ty))
                continue;
            nt = (mat_id_t)cells[ty][tx].type;
            if (nt == PT_WATR && rng_chance(1, 50)) {
                /* эталон: влага -> новое обычное растение */
                uint16_t oc = cells[y][x].ctype;
                set_cell(tx, ty, PT_PLNT);
                cells[ty][tx].ctype = oc;
                cells[ty][tx].life = 0;
            } else if (nt == PT_LAVA && rng_chance(1, 50)) {
                set_cell(x, y, PT_FIRE);
                cells[y][x].life = 4;
                return;
            } else if ((nt == PT_SMKE || nt == PT_CO2) && rng_chance(1, 50)) {
                /* эталон: поглощение дыма/CO2 с запасом жизни на фотосинтез */
                kill_cell(tx, ty);
                cells[y][x].life = (int16_t)(60 + (int)(rng_next() % 60u));
            } else if (nt == PT_WOOD && anyEmpty && rng_chance(1, 4)) {
                /* эталон: рядом с WOOD и пустым местом растёт VINE */
                int tries;
                for (tries = 0; tries < 8; tries++) {
                    int gx = x + d8dirs[rng_next() % 8u][0];
                    int gy = y + d8dirs[rng_next() % 8u][1];
                    if (in_bounds(gx, gy) && cells[gy][gx].type == PT_NONE &&
                        (gx != x || gy != y)) {
                        set_cell(gx, gy, PT_VINE);
                        temp_grid[gy][gx] = temp_grid[y][x];
                        break;
                    }
                }
            }
        }
    }
    if (!tree) {
        /* трава: растём вверх, становимся деревом */
        tx = x; ty = y - 1;
        if (in_bounds(tx, ty) && (cells[ty][tx].type == PT_NONE ||
            mat_table[cells[ty][tx].type].state == MAT_STATE_GAS)) {
            set_cell(tx, ty, PT_PLNT);
            cells[ty][tx].ctype = plnt_pack(1, 0, 0, 1);
        }
        cells[y][x].ctype = plnt_pack(1, 1, 0, 1);
        return;
    }
    tx = x + d8dirs[dir][0]; ty = y + d8dirs[dir][1];
    if (in_bounds(tx, ty) && (cells[ty][tx].type == PT_NONE ||
        mat_table[cells[ty][tx].type].state == MAT_STATE_GAS)) {
        set_cell(tx, ty, PT_PLNT);
        cells[ty][tx].ctype = plnt_pack(1, (phase + 1) & 3, dir, lf + 1);
        cells[y][x].ctype = plnt_pack(1, phase, dir, lf);
        /* ветвление */
        if (lf > 5 && rng_chance(1, 30)) {
            int sd = (dir + (rng_next() & 1 ? 1 : 7)) & 7;
            int sx = x + d8dirs[sd][0], sy = y + d8dirs[sd][1];
            if (in_bounds(sx, sy) && cells[sy][sx].type == PT_NONE) {
                set_cell(sx, sy, PT_PLNT);
                cells[sy][sx].ctype = plnt_pack(1, phase, sd, lf);
            }
        }
    } else {
        /* упёрлись (не верхушка): обычно стоим; редко поворачиваем вверх */
        if (rng_chance(1, 16))
            cells[y][x].ctype = plnt_pack(1, phase, 0, lf);
        else
            cells[y][x].ctype = plnt_pack(1, phase, dir, lf);
    }
}
static void update_seed_particle(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int tp = temp_grid[y][x];
    int k, wet = 0;
    if (tp > 470 && pv_at(x, y) > 500 && rng_chance(1, 150)) {
        set_cell(x, y, PT_MWAX);
        cells[y][x].ctype = 0;
        return;
    }
    if (tp > 700 || tp < 50) {
        c->ctype = 0;
        if (rng_chance(1, 20))
            kill_cell(x, y);
        mark_active(x, y);
        update_sand(x, y);
        return;
    }
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (in_bounds(nx, ny) && cells[ny][nx].type == PT_WATR)
            wet = 1;
    }
    if (wet) {
        if (c->ctype < 10)
            c->ctype++;
    } else if (c->ctype > 0 && rng_chance(1, 4)) {
        c->ctype--;
    }
    if (c->ctype > 3 && y > 0 && cells[y - 1][x].type == PT_NONE) {
        set_cell(x, y - 1, PT_PLNT);
        cells[y - 1][x].ctype = 0;
        c->ctype = 0;
        mark_active(x, y);
        return;
    }
    mark_active(x, y);
    update_sand(x, y);
}
static void update_vine(int x, int y)
{
    static const int8_t vdirs[5] = { 2, 3, 4, 5, 6 }; /* вправо, вниз-окрестность, влево */
    int k, d = vdirs[rng_next() % 5u];
    mark_active(x, y);
    if (rng_chance(1, 15)) { /* эталон: 1/15 - лоза становится растением */
        set_cell(x, y, PT_PLNT);
        cells[y][x].ctype = 0;
        return;
    }
    if (rng_chance(1, 2))
        return;
    for (k = 0; k < 5; k++) {
        int dd = vdirs[((d == 2 ? 0 : d == 3 ? 1 : d == 4 ? 2 : d == 5 ? 3 : 4) + k) % 5];
        int nx = x + d8dirs[dd][0], ny = y + d8dirs[dd][1];
        if (!in_bounds(nx, ny))
            continue;
        if (cells[ny][nx].type == PT_NONE) {
            set_cell(nx, ny, PT_VINE);
            set_cell(x, y, PT_PLNT);
            cells[y][x].ctype = 0;
            return;
        }
    }
}
static void update_yest(int x, int y)
{
    int tp = temp_grid[y][x];
    int k;
    mark_active(x, y);
    for (k = 0; k < 3; k++) {
        int d = (int)(rng_next() % 8u);
        int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
        if (!in_bounds(nx, ny))
            continue;
        if (cells[ny][nx].type == PT_DYST && rng_chance(1, 6)) {
            set_cell(nx, ny, PT_YEST); /* дрожжи колонизируют мёртвую пыль */
            break;
        }
    }
    if (tp > 300 && tp < 440) {
        int d = (int)(rng_next() % 8u);
        int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
        if (in_bounds(nx, ny) && cells[ny][nx].type == PT_NONE && rng_chance(1, 6))
            set_cell(nx, ny, PT_YEST);
    }
    /* дрожжи сыпучи: без опоры проседают вниз (эталон: powder-state) */
    if (!try_move(x, y, x, y + 1)) {
        int dir = dir_coin(x, y);
        if (!try_move(x, y, x + dir, y + 1))
            try_move(x, y, x - dir, y + 1);
    }
}
static void update_sing(int x, int y)
{
    /* Эталон SING.cpp: life - обратный отсчёт (ядро декрементит), tmp (ctype)
     * - счётчик поглощённого; давление тянется к -life; при life<1 - Pop!
     * с выбросом PHOT/NEUT/ELEC. Не поглощает только DMND. */
    sim_cell_t *c = &cells[y][x];
    int tmp = (int16_t)c->ctype;
    int dx, dy;
    mark_active(x, y);
    if (c->life < 1) {
        /* Pop!: давление +tmp по окрестности, выброс частиц из tmp */
        int count = tmp > 255 ? 3019 : (int)((tmp / 8.0) * (tmp / 8.0) * 3.14159);
        int tries = count > 400 ? 400 : count;
        int j;
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx * 4, ny = y + dy * 4;
                if (in_bounds(nx, ny))
                    pv_add_at(nx, ny, tmp * 10);
            }
        for (j = 0; j < tries; j++) {
            int ox = (int)(rng_next() % 5u) - 2, oy = (int)(rng_next() % 5u) - 2;
            int nx = x + ox, ny = y + oy;
            mat_id_t t;
            if (!in_bounds(nx, ny) || (mat_id_t)cells[ny][nx].type != PT_NONE)
                continue;
            t = (mat_id_t)(rng_next() % 3u);
            set_cell(nx, ny, t == 0 ? PT_PHOT : t == 1 ? PT_NEUT : PT_ELEC);
            cells[ny][nx].life = (int16_t)(rng_next() % 300u);
            temp_grid[ny][nx] = 15000;
            cells[ny][nx].update_frame = frame_id;
        }
        explode_at(x, y, 3);
        kill_cell(x, y);
        return;
    }
    /* давление тянется к вакууму -life (крест клеток, шаг 10%) */
    {
        static const int8_t cr[5][2] = { {0,0},{0,-1},{0,1},{-1,0},{1,0} };
        int target = -c->life * 10, k;
        for (k = 0; k < 5; k++) {
            int nx = x + cr[k][0], ny = y + cr[k][1];
            int p;
            if (!in_bounds(nx, ny))
                continue;
            p = pv_at(nx, ny);
            pv_add_at(nx, ny, (target - p) / 10);
        }
    }
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            if (t == PT_NONE || t == PT_DMND)
                continue;
            if (!rng_chance(1, 3))
                continue;
            c = &cells[y][x];
            if (t == PT_SING && o->life > 10) {
                if (c->life + o->life > 255)
                    continue;
                c->life = (int16_t)(c->life + o->life);
            } else {
                if (c->life + 3 > 255) {
                    if (t != PT_SING && rng_chance(1, 1000)) {
                        /* эталон: переполненная SING рождает новую в соседе */
                        int16_t tp = temp_grid[ny][nx];
                        set_cell(nx, ny, PT_SING);
                        temp_grid[ny][nx] = tp;
                        cells[ny][nx].life = (int16_t)(60 + (int)(rng_next() % 50u));
                        cells[ny][nx].update_frame = frame_id;
                    }
                    continue;
                }
                c->life = (int16_t)(c->life + 3);
                tmp++;
            }
            { int nt2 = temp_grid[y][x] + temp_grid[ny][nx];
              if (nt2 > 30000) nt2 = 30000;
              temp_grid[y][x] = (int16_t)nt2; }
            kill_cell(nx, ny);
        }
    }
    c = &cells[y][x];
    if ((mat_id_t)c->type == PT_SING) {
        c->ctype = (uint16_t)(int16_t)tmp;
        c->life--; /* PROP_LIFE_DEC ядра эталона */
        if (c->life < 1)
            mark_active(x, y); /* Pop! в следующем кадре */
    }
}

static void update_whol(int x, int y)
{
    mat_id_t self = (mat_id_t)cells[y][x].type;
    int k;
    mark_active(x, y);
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        mat_id_t nt;
        if (!in_bounds(nx, ny))
            continue;
        nt = (mat_id_t)cells[ny][nx].type;
        if (nt == PT_ANAR) {
            int at = temp_grid[ny][nx];
            int t = temp_grid[y][x];
            kill_cell(nx, ny);
            if (self == PT_BHOL || self == PT_WHOL)
                temp_grid[y][x] = (int16_t)(t - (at - t) / 2 - 500 < 0 ? 0 : t - (at - t) / 2 - 500);
            else
                temp_grid[y][x] = (int16_t)(t + (at - t) / 2 + 500);
        } else if (nt != PT_NONE && nt != self && !is_wall(nt) && rng_chance(1, 7)) {
            kill_cell(nx, ny); /* засосало */
        }
    }
}
static void update_vibr(int x, int y)
{
    /* Эталон VIBR.cpp: tmp копит тепло/давление/частицы; при tmp>1000 -
     * фитиль 750: искры по проводникам, сброс тепла, финал life==1:
     * превращается в EXOT + ELEC/PHOT/BREC вокруг. */
    sim_cell_t *c = &cells[y][x];
    int tmp = (int16_t)c->ctype;
    int tp = temp_grid[y][x];
    int pv = pv_at(x, y);
    int k;
    mark_active(x, y);
    if (c->life == 0) { /* зарядка */
        if (tp > 15) { tmp++; temp_grid[y][x] = (int16_t)(tp - 30); }
        else if (tp < -15) { tmp--; temp_grid[y][x] = (int16_t)(tp + 30); }
        if (pv > 25) { tmp += 7; pv_add_at(x, y, -10); }
        else if (pv < -25) { tmp -= 2; pv_add_at(x, y, 10); }
        for (k = 0; k < 8; k++) {
            int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
            mat_id_t nt;
            if (!in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            if (nt == PT_PHOT || nt == PT_ELEC || nt == PT_SPRK) {
                tmp += 20;
                kill_cell(nx, ny);
            }
        }
        if (tmp > 1000)
            c->life = 750; /* фитиль */
        c->ctype = (uint16_t)(int16_t)tmp;
        return;
    }
    /* взрывается: сначала искры по проводникам (life<300) */
    c->life--;
    if (c->life < 300) {
        int d = (int)(rng_next() % 8u);
        int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type != PT_NONE &&
            (mat_id_t)cells[ny][nx].type != PT_BREC &&
            is_conductor_type((mat_id_t)cells[ny][nx].type) &&
            cells[ny][nx].life == 0) {
            mat_id_t ct = (mat_id_t)cells[ny][nx].type;
            int16_t tt = temp_grid[ny][nx];
            set_cell(nx, ny, PT_SPRK);
            cells[ny][nx].life = 4;
            cells[ny][nx].ctype = ct;
            temp_grid[ny][nx] = tt;
        }
    }
    /* сброс тепла в случайного соседа (life<500) */
    if (c->life < 500 && tmp != 0) {
        int nx = x + (int)(rng_next() % 7u) - 3, ny = y + (int)(rng_next() % 7u) - 3;
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type != PT_NONE &&
            (mat_id_t)cells[ny][nx].type != PT_VIBR &&
            (mat_id_t)cells[ny][nx].type != PT_BVBR &&
            ((unsigned)cells[ny][nx].type >= (unsigned)PT_MAT_COUNT ||
             mat_heat_conduct[cells[ny][nx].type] != 0)) {
            int nt2 = temp_grid[ny][nx] + tmp * 3;
            if (nt2 > 30000) nt2 = 30000;
            temp_grid[ny][nx] = (int16_t)nt2;
            tmp = 0;
            c->ctype = 0;
        }
    }
    if (c->life == 1) {
        /* эталон: VIBR/BVBR -> EXOT + ELEC + PHOT + BREC */
        int j;
        for (j = 0; j < 3; j++) {
            int d = (int)(rng_next() % 8u);
            int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
            mat_id_t t = j == 0 ? PT_ELEC : j == 1 ? PT_PHOT : PT_BREC;
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE) {
                set_cell(nx, ny, t);
                temp_grid[ny][nx] = 30000;
                cells[ny][nx].update_frame = frame_id;
            }
        }
        set_cell(x, y, PT_EXOT);
        temp_grid[y][x] = 30000;
        cells[y][x].update_frame = frame_id;
        pv_add_at(x, y, 500);
        return;
    }
    if (c->life <= 0) {
        c->life = 1; /* страховка: финал в следующем кадре */
        mark_active(x, y);
    }
}

static void update_pcln(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mat_id_t self = (mat_id_t)c->type;
    int k;
    mark_active(x, y);
    if (c->life == 0 && c->ctype == 0)
        c->life = 10;
    if (c->life < 10) {
        c->life--;
        if (c->life < 0) { kill_cell(x, y); return; }
    }
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        sim_cell_t *nb;
        mat_id_t nt;
        if (!in_bounds(nx, ny))
            continue;
        nb = &cells[ny][nx];
        nt = (mat_id_t)nb->type;
        if (nt == PT_SPRK && nb->life >= 1 && nb->life <= 3) {
            if (self == PT_PCLN)
                c->life = (nb->ctype == PT_PSCN) ? 10 : 9;
            else
                c->life = (nb->ctype == PT_PSCN) ? 9 : 10;
        } else if ((nt == PT_PCLN || nt == PT_PVOD) && nb->life < c->life - 1) {
            nb->life = (int16_t)(c->life - 1);
        }
        /* чистка: PCLN убирает частицы (не стены), PVOD - стены */
        if (nt == PT_NONE || nt == PT_PCLN || nt == PT_PVOD)
            continue;
        if (self == PT_PCLN && !is_wall(nt) && rng_chance(1, 3))
            kill_cell(nx, ny);
        else if (self == PT_PVOD && is_wall(nt) && rng_chance(1, 3))
            kill_cell(nx, ny);
    }
}
static void update_conv(int x, int y)
{
    int k;
    mark_active(x, y);
    for (k = 0; k < 4; k++) {
        int d = (int)(rng_next() % 8u);
        int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
        mat_id_t nt;
        if (!in_bounds(nx, ny))
            continue;
        nt = (mat_id_t)cells[ny][nx].type;
        if (nt == PT_NONE || nt == PT_CLNE || nt == PT_PCLN || nt == PT_BCLN ||
            nt == PT_CONV || is_wall(nt))
            continue;
        set_cell(x, y, nt);
        if (nt == PT_LIFE)
            cells[y][x].ctype = cells[ny][nx].ctype;
        return;
    }
}
static void update_clne(int x, int y)
{
    /* Эталон CLNE: ctype пуст - запоминает тип соседа 3x3 (кроме других
     * клонеров и человечков), для LIFE/LAVA подтип соседа в life; ctype
     * задан - каждый кадр спавнит копию типа в случайную соседнюю клетку
     * (только в пустую: аналог create_part эталона). */
    sim_cell_t *c = &cells[y][x];
    mark_active(x, y);
    if (c->ctype == PT_NONE || (unsigned int)c->ctype >= (unsigned int)PT_MAT_COUNT) {
        int rx, ry;
        for (rx = -1; rx <= 1; rx++) {
            for (ry = -1; ry <= 1; ry++) {
                int nx = x + rx, ny = y + ry;
                sim_cell_t *nb;
                mat_id_t rt;
                if (!in_bounds(nx, ny))
                    continue;
                nb = &cells[ny][nx];
                rt = (mat_id_t)nb->type;
                if (rt == PT_NONE || rt == PT_CLNE || rt == PT_PCLN ||
                    rt == PT_BCLN || rt == PT_STKM || rt == PT_PBCN ||
                    rt == PT_STKM2 || is_wall(rt) ||
                    (unsigned int)rt >= (unsigned int)PT_MAT_COUNT) /* стены не клонируем: иначе CLNE на полу учит пол */
                    continue;
                c->ctype = rt; /* эталон без break: побеждает последний */
                c->life = (rt == PT_LIFE || rt == PT_LAVA) ? (int16_t)nb->ctype : 0;
            }
        }
        return;
    }
    if ((mat_id_t)c->ctype == PT_LIGH && !rng_chance(1, 30))
        return; /* эталон: LIGH клонируется редко */
    {
        int nx = x + (int)(rng_next() % 3u) - 1;
        int ny = y + (int)(rng_next() % 3u) - 1;
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE) {
            mat_id_t nt = (mat_id_t)c->ctype;
            set_cell(nx, ny, nt);
            if (nt == PT_LIFE) {
                cells[ny][nx].ctype = c->life > 0 ? (uint16_t)c->life : PT_NONE;
            } else if (nt == PT_LAVA && c->life > 0 &&
                       (unsigned int)c->life < (unsigned int)PT_MAT_COUNT &&
                       mat_high_trans[c->life] == PT_LAVA) {
                cells[ny][nx].ctype = (uint16_t)c->life; /* лава несёт свой тип */
            }
            cells[ny][nx].update_frame = frame_id;
        }
    }
}
static void update_spng(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int pv = pv_at(x, y);
    int limit = 50;
    int dx, dy, tmp = 0;
    mark_active(x, y);
    if (c->life < limit && pv <= 30 && pv >= -30 && temp_grid[y][x] <= 1008) {
        int den = (int)c->life * 200 + 500;
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                mat_id_t nt;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                nt = (mat_id_t)cells[ny][nx].type;
                switch (nt) {
                case PT_WATR: case PT_DSTW: case PT_FRZW:
                    if (c->life < limit && rng_chance(500, den)) {
                        c->life++;
                        kill_cell(nx, ny);
                    }
                    break;
                case PT_SLTW:
                    if (c->life < limit && rng_chance(50, den)) {
                        c->life++;
                        if (rng_chance(3, 4)) kill_cell(nx, ny);
                        else set_cell(nx, ny, PT_SALT);
                    }
                    break;
                case PT_CBNW:
                    if (c->life < limit && rng_chance(100, den)) {
                        c->life++;
                        set_cell(nx, ny, PT_CO2); /* SPNG + CBNW -> SPNG + CO2 */
                    }
                    break;
                case PT_PSTE:
                    if (c->life < limit && rng_chance(20, den)) {
                        c->life++;
                        set_cell(nx, ny, PT_CLST); /* SPNG + PSTE -> SPNG + CLST */
                    }
                    break;
                default:
                    break;
                }
            }
        }
    } else {
        /* переполнена/горячо/давление: отжимает воду в пустоту */
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                if ((mat_id_t)cells[ny][nx].type == PT_NONE && c->life >= 1) {
                    set_cell(nx, ny, PT_WATR); /* SPNG -> SPNG + WATR */
                    temp_grid[ny][nx] = temp_grid[y][x];
                    cells[ny][nx].update_frame = frame_id;
                    c->life--;
                }
            }
        }
    }
    /* диффузия насыщения между SPNG (9 трейдов, r=2) */
    {
        int trade;
        for (trade = 0; trade < 9; trade++) {
            int nx = x + (int)(rng_next() % 5u) - 2;
            int ny = y + (int)(rng_next() % 5u) - 2;
            sim_cell_t *o;
            int df;
            if (!(nx != x || ny != y) || !in_bounds(nx, ny))
                continue;
            if ((mat_id_t)cells[ny][nx].type != PT_SPNG)
                continue;
            o = &cells[ny][nx];
            if (c->life > o->life && c->life > 0) {
                df = c->life - o->life;
                if (df == 1) {
                    o->life++; c->life--;
                } else {
                    o->life += df / 2; c->life -= df / 2;
                }
                break;
            }
        }
    }
    /* огонь рядом: SPNG гасит пламя, сама сохнет и парит */
    if (c->life > 0) {
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                sim_cell_t *o;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                if ((mat_id_t)cells[ny][nx].type != PT_FIRE)
                    continue;
                o = &cells[ny][nx];
                tmp++;
                if (o->life > 60) o->life -= o->life / 60;
                else if (o->life > 2) o->life--;
            }
        }
    }
    if (tmp && c->life > 3)
        c->life -= c->life / 3;
    if (tmp > 1)
        tmp /= 2;
    if (tmp || temp_grid[y][x] >= 1008) {
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (!(dx || dy) || !in_bounds(nx, ny))
                    continue;
                if ((mat_id_t)cells[ny][nx].type == PT_NONE && c->life >= 1) {
                    /* SPNG -> SPNG + WTRV (пар остывает губку) */
                    set_cell(nx, ny, PT_WTRV);
                    temp_grid[ny][nx] = temp_grid[y][x];
                    cells[ny][nx].update_frame = frame_id;
                    tmp--;
                    c->life--;
                    temp_grid[y][x] = (int16_t)(temp_grid[y][x] - 200 < -2730 ? -2730 : temp_grid[y][x] - 200);
                }
            }
        }
    }
    if (c->life < 50)
        mark_active(x, y);
}

static void update_warp(int x, int y)
{
    int t2;
    mark_active(x, y);
    if (pv_at(x, y) > 2000) {
        temp_grid[y][x] = 9000;
        pv_add_at(x, y, -500);
        if (rng_chance(1, 50))
            set_cell(x, y, PT_ELEC);
    }
    for (t2 = 0; t2 < 5; t2++) {
        int d = (int)(rng_next() % 8u);
        int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
        mat_id_t nt;
        sim_cell_t tmp;
        int16_t tt;
        if (!in_bounds(nx, ny))
            continue;
        nt = (mat_id_t)cells[ny][nx].type;
        if (nt == PT_WARP || nt == PT_CLNE || nt == PT_BCLN || nt == PT_PCLN ||
            nt == PT_STKM || nt == PT_STKM2 || nt == PT_DMND)
            continue;
        tmp = cells[y][x];
        tt = temp_grid[y][x];
        cells[y][x] = cells[ny][nx];
        cells[ny][nx] = tmp;
        temp_grid[y][x] = temp_grid[ny][nx];
        temp_grid[ny][nx] = tt;
        cells[y][x].update_frame = frame_id;
        cells[ny][nx].update_frame = frame_id;
        cells[ny][nx].life = (int16_t)(cells[ny][nx].life + 4);
        mark_active(x, y);
        mark_active(nx, ny);
        if (is_gol_type((mat_id_t)cells[y][x].type)) gol_mark_tile(x, y);
        if (is_gol_type((mat_id_t)cells[ny][nx].type)) gol_mark_tile(nx, ny);
        return;
    }
}
static void update_wifi(int x, int y)
{
    int ch = (temp_grid[y][x] - 731) / 1000 + 1;
    int k;
    mark_active(x, y);
    if (ch < 0) ch = 0;
    if (ch >= WIFI_CHANNELS) ch = WIFI_CHANNELS - 1;
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        sim_cell_t *nb;
        mat_id_t nt;
        if (!in_bounds(nx, ny))
            continue;
        nb = &cells[ny][nx];
        nt = (mat_id_t)nb->type;
        if (nt == PT_SPRK && nb->ctype != PT_NSCN && nb->life >= 3) {
            wireless_next[ch] = 1;
        } else if (wireless_cur[ch] && nb->life <= 0 &&
                   (nt == PT_NSCN || nt == PT_PSCN || nt == PT_INWR)) {
            /* life<=0, не только ==0: приёмник из-под прошлой искры может
             * ещё тикать кулдаун - окно wireless_cur всего 1 кадр, иначе
             * повторный импульс канала теряется */
            set_cell(nx, ny, PT_SPRK);
            cells[ny][nx].life = 4;
            cells[ny][nx].ctype = nt;
        }
    }
}
static void update_boyl(int x, int y)
{
    static const int8_t cr[5][2] = { {0,0},{0,-1},{0,1},{-1,0},{1,0} };
    int limit = (temp_grid[y][x] + 2731) / 10;
    int k;
    mark_active(x, y);
    if (limit > 3000) limit = 3000;
    for (k = 0; k < 5; k++) {
        int nx = x + cr[k][0], ny = y + cr[k][1];
        int pv;
        if (!in_bounds(nx, ny))
            continue;
        pv = pv_at(nx, ny);
        if (pv < limit) { if (((frame_id + nx + ny) & 3) == 0) pv_add_at(nx, ny, 1); }
        else if (pv > limit) { if (((frame_id + nx + ny) & 3) == 0) pv_add_at(nx, ny, -1); }
    }
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (!in_bounds(nx, ny))
            continue;
        if (cells[ny][nx].type == PT_WATR && rng_chance(1, 30))
            set_cell(nx, ny, PT_FOG); /* эталон: BOYL + WATR -> BOYL + FOG */
        else if (cells[ny][nx].type == PT_O2 && rng_chance(1, 9)) {
            /* эталон: BOYL + O2 -> WATR (кислород убит) */
            kill_cell(nx, ny);
            set_cell(x, y, PT_WATR);
            cells[y][x].update_frame = frame_id;
            pv_add_at(x, y, 40);
            return;
        }
    }
}
static void update_gel(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int den, dx, dy;
    if (c->ctype > 100) c->ctype = 100;
    if ((int16_t)c->ctype < 0) c->ctype = 0;
    den = (int)c->ctype * 10 + 500;
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            mat_id_t nt;
            sim_cell_t *o;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            nt = (mat_id_t)o->type;
            switch (nt) {
            case PT_WATR: case PT_DSTW: case PT_FRZW:
                if (c->ctype < 100 && rng_chance(500, den)) {
                    c->ctype++;
                    kill_cell(nx, ny);
                }
                break;
            case PT_PSTE:
                if (c->ctype < 100 && rng_chance(20, den)) {
                    c->ctype++;
                    set_cell(nx, ny, PT_CLST); /* GEL + PSTE -> GEL + CLST */
                }
                break;
            case PT_SLTW:
                if (c->ctype < 100 && rng_chance(50, den)) {
                    c->ctype++;
                    if (rng_chance(3, 4)) kill_cell(nx, ny);
                    else set_cell(nx, ny, PT_SALT); /* GEL + SLTW -> GEL + SALT */
                }
                break;
            case PT_CBNW:
                if (c->ctype < 100 && rng_chance(100, den)) {
                    c->ctype++;
                    set_cell(nx, ny, PT_CO2); /* GEL + CBNW -> GEL + CO2 */
                }
                break;
            case PT_SPNG:
                /* концентрация SPNG <-> GEL */
                if (o->life > 0 && c->ctype < 100 && (int)o->life + 1 > (int16_t)c->ctype) {
                    o->life--;
                    c->ctype++;
                } else if ((int16_t)c->ctype > 0 && (int)o->life + 1 < (int16_t)c->ctype) {
                    o->life++;
                    c->ctype--;
                }
                break;
            case PT_GEL:
                if ((int16_t)o->ctype + 1 < (int16_t)c->ctype) {
                    o->ctype++;
                    c->ctype--;
                }
                break;
            case PT_BASE:
                /* BASE отсасывает воду из геля */
                if ((int16_t)c->ctype > 0 && o->life > 1) {
                    o->life--;
                    c->ctype--;
                }
                break;
            default:
                break;
            }
        }
    }
}

static void update_soap(int x, int y)
{
    /* Упрощённый SOAP: пузырь (ctype&1) всплывает, обычная мыльная плёнка
     * течёт и держится на GLAS; с OIL - пена (обмен скоростей). */
    sim_cell_t *c = &cells[y][x];
    int k, pv = pv_at(x, y);
    mark_active(x, y);
    if (pv > 5 || pv < -5) { /* эталон: |pv|>0.5 сдувает пузырь */
        c->ctype |= 1;
        c->life = 10;
    }
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_SOAP)
            c->ctype |= 2;
    }
    {   /* эталон: SOAP + OIL - пена: скорости выравниваются (r2) */
        int dx, dy;
        for (dy = -2; dy <= 2; dy++)
            for (dx = -2; dx <= 2; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && in_bounds(nx, ny) &&
                    (mat_id_t)cells[ny][nx].type == PT_OIL) {
                    sim_cell_t *o = &cells[ny][nx];
                    int avx = (c->vx + o->vx) / 2, avy = (c->vy + o->vy) / 2;
                    c->vx = (int8_t)avx; o->vx = (int8_t)avx;
                    c->vy = (int8_t)avy; o->vy = (int8_t)avy;
                }
            }
    }
    if (c->ctype & 1) { /* пузырь: всплываем */
        if (y > 0 && try_move(x, y, x, y - 1))
            return;
        if (rng_chance(1, 2)) {
            int dir = dir_coin(x, y);
            if (y > 0 && x + dir >= 0 && x + dir < SIM_WIDTH && try_move(x, y, x + dir, y - 1))
                return;
        }
        /* упёрлись в твёрдое: пузырь отсоединяется (эталон detach) */
        if (y > 0 && (mat_id_t)cells[y - 1][x].type != PT_NONE &&
            mat_table[cells[y - 1][x].type].state == MAT_STATE_SOLID)
            c->ctype &= (uint16_t)~1u;
    } else {
        /* плёнка держится на стекле (эталон: GLAS не отсоединяет SOAP) */
        for (k = 0; k < 8; k++) {
            int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_GLAS)
                return;
        }
        if (try_move(x, y, x, y + 1))
            return;
        { int dir = dir_coin(x, y);
          if (try_move(x, y, x + dir, y + 1))
              return;
          try_move(x, y, x - dir, y + 1); }
    }
}
static void update_fog(int x, int y)
{
    mark_active(x, y);
    if (rng_chance(1, 250)) { kill_cell(x, y); return; }
    if (y > 0 && try_move(x, y, x, y - 1))
        return;
    { int dir = dir_coin(x, y);
      if (y > 0 && try_move(x, y, x + dir, y - 1))
          return;
      try_move(x, y, x + dir, y); }
}
static void update_emp(int x, int y)
{
    int k, dx, dy;
    mark_active(x, y);
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (!in_bounds(nx, ny))
            continue;
        if (cells[ny][nx].type == PT_SPRK && cells[ny][nx].life >= 1) {
            for (dy = -2; dy <= 2; dy++) {
                for (dx = -2; dx <= 2; dx++) {
                    int ax = x + dx, ay = y + dy;
                    mat_id_t nt;
                    if (!in_bounds(ax, ay))
                        continue;
                    nt = (mat_id_t)cells[ay][ax].type;
                    if ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
                        (mat_flags[nt] & MF_CONDUCTOR))
                        pv_add_at(ax, ay, 120);
                    else if (is_explosive_type_raw(nt))
                        ignite_cell(ax, ay, fuse_delay(nt));
                }
            }
            kill_cell(x, y);
            set_cell(x, y, PT_SPRK);
            cells[y][x].life = 4;
            return;
        }
    }
}

/* PROT: снятие искры, DEUT-имплозия, LCRY->PHOT, EXOT, WIFI-температура,
 * RSSS, мутация SEED, горячий поджог, синтез тяжёлых элементов (эталон PROT.cpp). */
static void prot_fuse_apply(int x, int y, int tmp)
{
    mat_id_t el;
    int tung = 0, dx, dy;
    if (tmp > 500000) el = PT_AMTR;
    else if (tmp > 700) el = PT_PLUT;
    else if (tmp > 420) el = PT_URAN;
    else if (tmp > 310) el = PT_POLO;
    else if (tmp > 250) el = PT_PLSM;
    else if (tmp > 100) el = PT_O2;
    else if (tmp > 50) el = PT_CO2;
    else return;
    if (tmp > 500000) {
        /* эталон: PROT >500000 рядом с TUNG -> AMTR, иначе SING */
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && in_bounds(nx, ny) &&
                    (mat_id_t)cells[ny][nx].type == PT_TUNG)
                    tung = 1;
            }
        if (!tung)
            el = PT_SING;
    }
    set_cell(x, y, el);
    { int tt = tmp * 1000 - 2730;
      if (tt > 30000) tt = 30000;
      if (tt < -2730) tt = -2730;
      temp_grid[y][x] = (int16_t)tt; }
}

static void update_prot(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int dx, dy, pt, any = 0;
    mark_active(x, y);
    pt = temp_grid[y][x];
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t t;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            t = (mat_id_t)o->type;
            if (t == PT_NONE)
                continue;
            any = 1;
            if ((mat_id_t)c->type != PT_PROT)
                return; /* клетка уже сменилась (SPRK-поглощение и т.п.) */
            switch (t) {
            case PT_SPRK: {
                /* эталон: PROT снимает искру - становится её проводником */
                mat_id_t sp = (mat_id_t)o->ctype;
                int sl = o->life;
                if ((unsigned)sp < (unsigned)PT_MAT_COUNT && sp != PT_NONE &&
                    is_conductor_type(sp)) {
                    set_cell(x, y, sp);
                    cells[y][x].life = (int16_t)(44 + sl);
                    cells[y][x].update_frame = frame_id;
                    kill_cell(nx, ny);
                    return;
                }
                break;
            }
            case PT_DEUT: {
                /* эталон: DEUT-имплозия - DEUT превращается в PROT(ы) */
                int ch = -(pv_at(x, y) / 10 - 4) + (o->life > 0 ? o->life / 100 : 0);
                int dl = o->life;
                if (ch > 0 && rng_chance(ch, 200)) {
                    int dt = temp_grid[ny][nx] + dl * 5000;
                    if (dt > 30000) dt = 30000;
                    set_cell(nx, ny, PT_PROT);
                    cells[ny][nx].life = 680;
                    temp_grid[ny][nx] = (int16_t)dt;
                    pv_add_at(nx, ny, -60);
                    mark_active(nx, ny);
                }
                break;
            }
            case PT_LCRY:
                /* эталон: PROT + LCRY -> PHOT */
                if (o->life > 5 && rng_chance(1, 10)) {
                    int ol = c->life;
                    set_cell(x, y, PT_PHOT);
                    cells[y][x].life = (int16_t)(ol * 2);
                    cells[y][x].ctype = 0xFFFF;
                    cells[y][x].update_frame = frame_id;
                    return;
                }
                break;
            case PT_EXOT:
                o->ctype = PT_PROT;
                break;
            case PT_WIFI: {
                /* эталон: WIFI греется/охлаждается полосами температуры PROT */
                int chg = 0;
                if (pt < -1000) chg = -10000;
                else if (pt < 0) chg = -1000;
                else if (pt > 2000) chg = 10000;
                else if (pt > 1000) chg = 1000;
                if (chg) {
                    int nt2 = temp_grid[ny][nx] + chg;
                    if (nt2 > 30000) nt2 = 30000;
                    if (nt2 < -2730) nt2 = -2730;
                    temp_grid[ny][nx] = (int16_t)nt2;
                }
                break;
            }
            case PT_RSSS:
                /* эталон: PROT уничтожает RSSS и самогибнет */
                kill_cell(nx, ny);
                kill_cell(x, y);
                return;
            case PT_SEED:
                /* эталон: PROT мутирует гены семечка */
                if (rng_chance(1, 2)) {
                    o->ctype ^= (uint16_t)(1u << (rng_next() % 16u));
                    mark_active(nx, ny);
                }
                break;
            case PT_PROT: {
                /* эталон (приближение без скоростей): слияние протонов копит tmp */
                if (rng_chance(1, 90)) {
                    int tmp = (int)o->ctype + 10 + (int)(rng_next() % 25u);
                    kill_cell(x, y);
                    if (tmp > 50)
                        prot_fuse_apply(nx, ny, tmp);
                    else {
                        cells[ny][nx].ctype = (uint16_t)tmp;
                        mark_active(nx, ny);
                    }
                    return;
                }
                break;
            }
            default:
                /* эталон: горячий PROT (>500C) поджигает горючее и взрывное */
                if (pt > 5000 && (is_flammable_generic(t) || t == PT_BANG ||
                    t == PT_GUNP || t == PT_NITR || t == PT_CLST || t == PT_FWRK ||
                    t == PT_PLEX || t == PT_C5 || t == PT_FIRW || t == PT_RBDM ||
                    t == PT_LRBD)) {
                    set_cell(nx, ny, PT_FIRE);
                    temp_grid[ny][nx] = (int16_t)(pt + 200 > 30000 ? 30000 : pt + 200);
                    pv_add_at(nx, ny, 10);
                }
                break;
            }
            /* эталон: температура соседей тянется к температуре PROT (кроме WIFI) */
            if (t != PT_WIFI && (mat_id_t)cells[ny][nx].type != PT_NONE) {
                int nt2 = temp_grid[ny][nx];
                int nv = nt2 + (pt - nt2) / 4;
                temp_grid[ny][nx] = (int16_t)nv;
            }
        }
    }
    /* эталон: одинокий PROT медленно распадается */
    if (!any && c->life > 0) {
        if (--c->life <= 0)
            kill_cell(x, y);
    }
}

static void update_phot(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mat_id_t nt;
    int nx, ny;
    if (c->life == 0)
        c->life = 600;
    if (--c->life <= 0) { kill_cell(x, y); return; }
    if (c->vx == 0 && c->vy == 0) {
        int d = (int)(rng_next() % 8u);
        c->vx = d8dirs[d][0];
        c->vy = d8dirs[d][1];
    }
    nx = x + c->vx; ny = y + c->vy;
    if (!in_bounds(nx, ny)) { kill_cell(x, y); return; }
    nt = (mat_id_t)cells[ny][nx].type;
    if (nt == PT_NONE || (unsigned)nt < (unsigned)PT_MAT_COUNT &&
        (mat_table[nt].state == MAT_STATE_GAS || mat_table[nt].state == MAT_STATE_LIQUID)) {
        sim_cell_t tmp = *c;
        int16_t tt = temp_grid[y][x];
        if (nt != PT_NONE) { /* обмен с газом/жидкостью */
            sim_cell_t back = cells[ny][nx];
            int16_t tb = temp_grid[ny][nx];
            cells[ny][nx] = tmp;
            cells[y][x] = back;
            temp_grid[ny][nx] = tt;
            temp_grid[y][x] = tb;
        } else {
            cells[ny][nx] = tmp;
            cells[y][x].type = PT_NONE;
            cells[y][x].life = 0;
            cells[y][x].vx = cells[y][x].vy = 0;
            cells[y][x].ctype = PT_NONE;
            temp_grid[ny][nx] = tt;
            temp_grid[y][x] = 220;
        }
        cells[ny][nx].update_frame = frame_id;
        cells[y][x].update_frame = frame_id;
        mark_active(x, y);
        mark_active(nx, ny);
    } else {
        pv_add_at(nx, ny, 12); /* фотон бьётся и отдаёт энергию */
        kill_cell(x, y);
    }
}

/* v34: FUSE по эталону. life=50/tmp(ctype)=50 - спящий бикфордов шнур.
 * Искра в 5x5 или жар >=700C переводят life в 39; дальше life-- каждый кадр,
 * с шансом 1/100 вспышка PLSM у случайного соседа; при life<=0 клетка
 * становится PLSM. tmp: pv>2.7 (у нас pv_at>27) срезает tmp в 39, дальше
 * tmp-- и при tmp<=0 FUSE превращается в инертный FSEP. */
static void update_fuse(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int rx, ry;
    mark_active(x, y);
    if (c->life <= 0) {
        set_cell(x, y, PT_PLSM);
        cells[y][x].life = 50;
        return;
    }
    if (c->life < 40) {
        c->life--;
        if (rng_chance(1, 100)) {
            int nx = x + (int)(rng_next() % 3u) - 1;
            int ny = y + (int)(rng_next() % 3u) - 1;
            if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_NONE) {
                set_cell(nx, ny, PT_PLSM);
                cells[ny][nx].life = 50;
            }
        }
    }
    if (pv_at(x, y) > 27 && (int)c->ctype > 40)
        c->ctype = 39;
    else if ((int)c->ctype <= 0) {
        set_cell(x, y, PT_FSEP);
        return;
    } else if ((int)c->ctype < 40)
        c->ctype--;
    for (ry = -2; ry <= 2; ry++)
        for (rx = -2; rx <= 2; rx++) {
            int nx = x + rx, ny = y + ry;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            if ((mat_id_t)cells[ny][nx].type == PT_SPRK ||
                (temp_grid[y][x] >= 7000 && rng_chance(1, 20))) {
                if (c->life > 40)
                    c->life = 39;
            }
        }
}

/* v34: DLAY по эталону: проводник с задержкой в кадрах, равной его
 * температуре в C (нагрев HEAT увеличивает задержку). Искра от PSCN
 * (ctype=PSCN, life 1..3) в 5x5 при life==0 запускает отсчёт
 * life=tempC; DLAY-соседи синхронизируются; когда отсчёт проходит 1,
 * соседний NSCN превращается в искру. */
static void update_dlay(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int oldl = c->life;
    int rx, ry;
    if (c->life > 0) {
        c->life--;
        mark_active(x, y); /* отсчёт не должен уснуть */
    }
    if (temp_grid[y][x] <= 10)
        temp_grid[y][x] = 10; /* эталон: temp не ниже 1C */
    for (ry = -2; ry <= 2; ry++)
        for (rx = -2; rx <= 2; rx++) {
            int nx = x + rx, ny = y + ry;
            sim_cell_t *n;
            mat_id_t nt;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            n = &cells[ny][nx];
            nt = (mat_id_t)n->type;
            if (nt == PT_INSL)
                continue; /* parts_avg с INSL */
            if (nt == PT_SPRK && c->life == 0 && n->life > 0 && n->life < 4 &&
                n->ctype == PT_PSCN) {
                c->life = (int16_t)(temp_grid[y][x] / 10);
                mark_active(x, y);
            } else if (nt == PT_DLAY) {
                if (c->life == 0 && n->life != 0) {
                    c->life = n->life;
                    if (n->update_frame != frame_id)
                        c->life--;
                    mark_active(x, y);
                } else if (c->life != 0 && n->life == 0) {
                    n->life = c->life;
                    if (n->update_frame != frame_id)
                        n->life++;
                    mark_active(nx, ny);
                }
            } else if (nt == PT_NSCN && oldl == 1) {
                set_cell(nx, ny, PT_SPRK);
                cells[ny][nx].ctype = PT_NSCN; /* эталон: create_part(SPRK) сохраняет тип клетки под искрой - иначе клетка умирает вместе с искрой */
                cells[ny][nx].update_frame = frame_id;
            }
        }
}

/* v34: EMBR по эталону: угольки, жизнь 50 кадров; гаснут при касании
 * твёрдого/жидкости/порошка (кроме SPARKSETTLE: BOMB/DMG/EMBR/GLAS/IGNT/PTNM).
 * Эталон гасит и от TYPE_PART (газы тоже), у нас газы пропускаем. */
static void update_embr(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int rx, ry;
    if (--c->life <= 0) {
        kill_cell(x, y);
        return;
    }
    mark_active(x, y);
    for (ry = -1; ry <= 1; ry++)
        for (rx = -1; rx <= 1; rx++) {
            int nx = x + rx, ny = y + ry;
            mat_id_t nt;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            if (nt == PT_BOMB || nt == PT_DMG || nt == PT_EMBR || nt == PT_GLAS ||
                nt == PT_IGNT || nt == PT_PTNM)
                continue;
            if ((unsigned)nt < (unsigned)PT_MAT_COUNT && nt != PT_NONE &&
                mat_table[nt].state != MAT_STATE_GAS) {
                kill_cell(x, y);
                return;
            }
        }
    update_sand(x, y);
}

/* v34: FRZZ по эталону: морозный порошок; соседняя вода с шансом 1/20
 * превращается в FRZW (life=100), сам FRZZ при этом тратится. */
static void update_frzz(int x, int y)
{
    int rx, ry;
    for (ry = -1; ry <= 1; ry++)
        for (rx = -1; rx <= 1; rx++) {
            int nx = x + rx, ny = y + ry;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            if ((mat_id_t)cells[ny][nx].type == PT_WATR && rng_chance(1, 20)) {
                set_cell(nx, ny, PT_FRZW);
                cells[ny][nx].life = 100;
                kill_cell(x, y);
                return;
            }
        }
    update_sand(x, y);
}

/* v34: сенсоры переписаны по эталону (LSNS/TSNS/VSNS/DTEC/PSNS).
 * Сенсор сам в искру НЕ превращается: детект ставит life=1, в следующем
 * кадре сенсор искрит проводников в 5x5 (sensor_spark_neighbors).
 * tmp2 (радиус детекта) у нас в vx (default 2, кламп 25), tmp (режим)
 * в ctype; у DTEC ctype = тип-цель. Режимы 1/3 (сериализация в FILT)
 * не реализованы. PTCT/NTCT - терморезисторы: только самоохлаждение,
 * гейтинг проводимости - в update_sprk. */
static void sensor_spark_neighbors(int x, int y)
{
    int rx, ry;
    for (ry = -2; ry <= 2; ry++)
        for (rx = -2; rx <= 2; rx++) {
            int nx = x + rx, ny = y + ry;
            sim_cell_t *c;
            mat_id_t rt;
            if (!(rx || ry) || !in_bounds(nx, ny))
                continue;
            c = &cells[ny][nx];
            rt = (mat_id_t)c->type;
            if (rt == PT_INSL || rt == PT_RSSS)
                continue; /* parts_avg: изоляция блокирует */
            if (!is_conductor_type(rt))
                continue;
            if (rt == PT_WATR || rt == PT_SLTW || rt == PT_NTCT || rt == PT_PTCT ||
                rt == PT_INWR)
                continue; /* эталон-исключения */
            if (c->life != 0)
                continue;
            c->ctype = rt;
            c->type = PT_SPRK;
            c->life = 4;
            c->update_frame = frame_id;
            mark_active(nx, ny);
        }
}

static void update_sensor(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mat_id_t self = (mat_id_t)c->type;
    int tp = temp_grid[y][x];
    int triggered = 0;
    mark_active(x, y);
    if (self == PT_PTCT || self == PT_NTCT) {
        /* терморезисторы: самоохлаждение 2.5K/кадр к комнатной (эталон) */
        if (tp > 220)
            temp_grid[y][x] = (int16_t)(tp - 25 < 220 ? 220 : tp - 25);
        return;
    }
    if (c->life > 0) { /* сработал в прошлом кадре - искрим соседей */
        c->life = 0;
        sensor_spark_neighbors(x, y);
    }
    if (self == PT_PSNS) {
        int mode = (int)c->ctype;
        if (mode == 0 && pv_at(x, y) > tp)
            triggered = 1; /* pv (наш x10) против температуры в C (наша x10) */
        else if (mode == 2 && pv_at(x, y) < tp)
            triggered = 1;
    } else {
        int rd = c->vx;
        int mode = (int)c->ctype;
        int rx, ry;
        if (rd > 25) rd = 25;
        if (rd < 0) rd = 0;
        for (ry = -rd; ry <= rd && !triggered; ry++)
            for (rx = -rd; rx <= rd && !triggered; rx++) {
                int nx = x + rx, ny = y + ry;
                sim_cell_t *n;
                mat_id_t nt;
                if (!(rx || ry) || !in_bounds(nx, ny))
                    continue;
                n = &cells[ny][nx];
                nt = (mat_id_t)n->type;
                switch (self) {
                case PT_TSNS: {
                    int ntp = temp_grid[ny][nx];
                    if (nt == PT_TSNS || nt == PT_METL)
                        break;
                    if (mode == 0 && ntp > tp)
                        triggered = 1;
                    else if (mode == 2 && ntp < tp)
                        triggered = 1;
                    break; }
                case PT_LSNS:
                    if (nt == PT_METL)
                        break;
                    if (mode == 0 && n->life > tp / 10)
                        triggered = 1;
                    else if (mode == 2 && n->life <= tp / 10)
                        triggered = 1;
                    break;
                case PT_VSNS: {
                    int vm;
                    if (nt == PT_VSNS)
                        break;
                    if ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
                        mat_table[nt].state == MAT_STATE_SOLID)
                        break;
                    /* скорость эталона ~ наша/4 (нейтрон 118 ~ 29.5) */
                    vm = (int)(sqrtf((float)n->vx * (float)n->vx +
                                     (float)n->vy * (float)n->vy) / 4.0f);
                    if (mode == 0 && vm > tp / 10)
                        triggered = 1;
                    else if (mode == 2 && vm <= tp / 10)
                        triggered = 1;
                    break; }
                case PT_DTEC:
                    if (mode != PT_NONE && nt == (mat_id_t)mode)
                        triggered = 1;
                    break;
                default:
                    break;
                }
            }
    }
    if (triggered)
        c->life = 1;
}

/* GENR - обмотка генератора: вплотную к ступице крутящегося коленвала
 * бьёт искрами во все соседние проводники; частота - от оборотов. */

/* Лампочка накаливания: пока рядом искра - нить раскаляется и светится,
 * без искры остывает. Искра идёт сквозь лампу как по проводнику. */
static void update_lamp(int x, int y)
{
    int16_t *tp = &temp_grid[y][x];
    int k, powered = 0;
    mark_active(x, y);
    for (k = 0; k < 8; k++) {
        int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
        if (in_bounds(nx, ny) && (mat_id_t)cells[ny][nx].type == PT_SPRK) {
            powered = 1;
            break;
        }
    }
    if (powered) {
        int nt = *tp + (9500 - *tp) / 3;
        if (nt > 12000) nt = 12000;
        if (nt < *tp) nt = *tp; /* раскалённая извне лампа не гаснет от тока */
        *tp = (int16_t)nt;
    } else if (*tp > 220) {
        *tp = (int16_t)(*tp + (220 - *tp) / 24 - 1);
        if (*tp < 220) *tp = 220;
    }
}

static void update_genr(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    float om = 0;
    int ei, k;
    mark_active(x, y);
    for (ei = 0; ei < ENG_MAX; ei++) {
        engine_t *e = &engines[ei];
        int dx, dy;
        if (!e->active)
            continue;
        dx = x - e->ox; dy = y - e->oy;
        if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1 && (dx || dy)) {
            om = e->omega;
            break;
        }
    }
    if (fabsf(om) < 0.004f)
        return; /* не крутится - тока нет */
    c->life += (int16_t)(fabsf(om) * 900.0f);
    if (c->life >= 1000) {
        c->life -= 1000;
        for (k = 0; k < 8; k++) {
            int nx = x + d8dirs[k][0], ny = y + d8dirs[k][1];
            mat_id_t nt;
            if (!in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            if ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
                (mat_flags[nt] & MF_CONDUCTOR) && cells[ny][nx].life == 0) {
                set_cell(nx, ny, PT_SPRK);
                cells[ny][nx].life = 4;
                cells[ny][nx].ctype = nt;
            }
        }
    }
}

/* Логический вентиль: искра у левого/правого соседа = вход 1
 * (запоминается на 64 кадра, ctype: hi-байт - левый, lo-байт - правый).
 * Запас нужен схемам на WI FI: импульс идёт раз в 16 кадров, а доставка
 * может пропускать цикл-другой (кулдаун приёмника после искры, фаза
 * отправителя) - без запаса обратные связи защёлок проседают и схемы
 * начинают импульсить с провалами.
 * AND/OR/XOR: выход искрой вверх и вниз. NOT: вход слева, выход вправо. */
static void update_gate(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    mat_id_t type = (mat_id_t)c->type;
    int tW = (c->ctype >> 8) & 0xFF, tE = c->ctype & 0xFF;
    int out = 0, k;
    mark_active(x, y);
    if (tW > 0) tW--;
    if (tE > 0) tE--;
    if (in_bounds(x - 1, y) && (mat_id_t)cells[y][x - 1].type == PT_SPRK)
        tW = 64;
    if (in_bounds(x + 1, y) && (mat_id_t)cells[y][x + 1].type == PT_SPRK)
        tE = 64;
    c->ctype = (uint16_t)((tW << 8) | tE);
    switch (type) {
    case PT_ANDG: out = tW > 0 && tE > 0; break;
    case PT_ORG:  out = tW > 0 || tE > 0; break;
    case PT_XORG: out = (tW > 0) != (tE > 0); break;
    case PT_NOTG: out = tW == 0; break;
    default: break;
    }
    if (!out)
        return;
    if (((frame_id + x * 7 + y * 13) & 0xF) != 0)
        return; /* импульс раз в 16 кадров */
    { static const int8_t d_and[2][2] = { {0,-1}, {0,1} };
      static const int8_t d_not[1][2] = { {1,0} };
      const int8_t (*dirs)[2] = (type == PT_NOTG) ? d_not : d_and;
      int nd = (type == PT_NOTG) ? 1 : 2;
      for (k = 0; k < nd; k++) {
          int nx = x + dirs[k][0], ny = y + dirs[k][1];
          mat_id_t nt;
          if (!in_bounds(nx, ny))
              continue;
          nt = (mat_id_t)cells[ny][nx].type;
          /* life<=0: клетка после искры ещё в кулдауне (life<0) - она уже
           * восстановленный проводник, искрить можно; иначе выход, который
           * обходится после вентиля (NOT вправо, AND вниз), пропускал
           * каждый второй импульс */
          if ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
              (mat_flags[nt] & MF_CONDUCTOR) && cells[ny][nx].life <= 0) {
              set_cell(nx, ny, PT_SPRK);
              cells[ny][nx].life = 4;
              cells[ny][nx].ctype = nt;
          }
      } }
}

static void update_btry(int x, int y)
{
    sim_cell_t *c = &cells[y][x];
    int k;
    mark_active(x, y);
    if (c->life <= 0)
        c->life = (int16_t)(80 + (int)(rng_next() % 40u));
    if (--c->life <= 0) {
        { int start = (int)(rng_next() % 8u);
        for (k = 0; k < 8; k++) {
            int d = (start + k) & 7;
            int nx = x + d8dirs[d][0], ny = y + d8dirs[d][1];
            mat_id_t nt;
            if (!in_bounds(nx, ny))
                continue;
            nt = (mat_id_t)cells[ny][nx].type;
            if ((unsigned)nt < (unsigned)PT_MAT_COUNT &&
                (mat_flags[nt] & MF_CONDUCTOR) && cells[ny][nx].life == 0) {
                set_cell(nx, ny, PT_SPRK);
                cells[ny][nx].life = 4;
                cells[ny][nx].ctype = nt;
                break;
            }
        } }
        c->life = (int16_t)(80 + (int)(rng_next() % 40u));
    }
}
static void update_exot(int x, int y)
{
    /* Эталон EXOT.cpp: tmp2 (в vx|vy) растёт у WARP; заряженный нейтроном
     * (life>1337) в начале цикла tmp превращается в тип соседа; у LAVA(TTAN/
     * GOLD) гибнет, оставив LAVA(VIBR); tmp2>6000 -> WARP. */
    sim_cell_t *c = &cells[y][x];
    int tmp2 = (((uint8_t)c->vx) << 8) | (uint8_t)c->vy;
    int phase = (int)((frame_id + (uint32_t)x * 31u + (uint32_t)y * 17u) % 250u);
    int hot = phase < 5; /* tmp>245: первые 5 кадров цикла 250 */
    int dx, dy;
    mark_active(x, y);
    for (dy = -2; dy <= 2; dy++) {
        for (dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            sim_cell_t *o;
            mat_id_t rt;
            if (!(dx || dy) || !in_bounds(nx, ny))
                continue;
            o = &cells[ny][nx];
            rt = (mat_id_t)o->type;
            if (rt == PT_WARP) {
                if (tmp2 > 2000 && rng_chance(1, 100))
                    tmp2 += 100;
            } else if (rt == PT_EXOT) {
                if (o->ctype == PT_PROT)
                    c->ctype = PT_PROT;
                if (o->life == 1500 && rng_chance(1, 1000))
                    c->life = 1500;
            } else if (rt == PT_LAVA) {
                if (o->ctype == PT_TTAN || o->ctype == PT_GOLD) {
                    if (rng_chance(1, 10)) {
                        o->ctype = PT_VIBR; /* эталон: EXOT + LAVA(TTAN/GOLD) -> LAVA(VIBR) */
                        kill_cell(x, y);
                        return;
                    }
                } else if (o->ctype == PT_VIBR) {
                    if (rng_chance(1, 1000)) {
                        kill_cell(x, y); /* эталон: LAVA(VIBR) убивает остаток EXOT */
                        return;
                    }
                }
            }
            if (hot && c->life > 1337 && rt != PT_NONE &&
                rt != PT_EXOT && rt != PT_BREC && rt != PT_DMND && rt != PT_CLNE &&
                rt != PT_PRTI && rt != PT_PRTO && rt != PT_PCLN && rt != PT_VOID &&
                rt != PT_NBHL && rt != PT_WARP) {
                /* эталон: заряженный EXOT становится типом соседа */
                int16_t tp = temp_grid[y][x];
                set_cell(x, y, rt);
                temp_grid[y][x] = tp;
                cells[y][x].update_frame = frame_id;
                return;
            }
        }
    }
    c = &cells[y][x];
    if ((mat_id_t)c->type != PT_EXOT)
        return;
    tmp2--;
    if (tmp2 < 1)
        tmp2 = 1;
    else if (tmp2 > 6000) {
        tmp2 = 10000;
        if (c->life < 1001) {
            /* эталон: EXOT с большим tmp2 становится WARP */
            int16_t tp = temp_grid[y][x];
            set_cell(x, y, PT_WARP);
            temp_grid[y][x] = tp;
            cells[y][x].update_frame = frame_id;
            return;
        }
    }
    c->vx = (int8_t)((tmp2 >> 8) & 0xFF);
    c->vy = (int8_t)(tmp2 & 0xFF);
}


static void process_tiles(int ty_lo, int ty_hi)
{
    int ty, tx;
    int left_to_right = (frame_id & 1u) == 0u; /* чередование направления по X - на весь проход */
    for (ty = ty_lo; ty < ty_hi; ty++) { /* сверху вниз, как раньше */
        int y0 = ty << TILE_SHIFT;
        int y, xi;
        for (tx = 0; tx < TILE_COLS; tx++) {
            int x0;
            if (!tile_active[ty][tx])
                continue;
            tile_dirty[ty] = 1; /* строки этого тайла рендер пересканирует */
            x0 = tx << TILE_SHIFT;
            for (y = y0; y < y0 + (1 << TILE_SHIFT); y++) {
                for (xi = 0; xi < (1 << TILE_SHIFT); xi++) {
                    int x = left_to_right ? (x0 + xi)
                                          : (x0 + ((1 << TILE_SHIFT) - 1 - xi));
                    sim_cell_t *cell = &cells[y][x];
                    mat_id_t type = (mat_id_t)cell->type;

                    if (type == PT_NONE || cell->update_frame == frame_id)
                        continue;
                    if ((unsigned int)type < (unsigned int)PT_MAT_COUNT &&
                        (mat_flags[(unsigned int)type] & MF_KEEP))
                        mark_active(x, y); /* тайл не спит: у типа своя динамика */
                    /* быстрый путь: обычные типы идут сразу в большой switch,
                     * мимо цепочки из ~25 редких early-if проверок на клетку */
                    if ((unsigned int)type < (unsigned int)PT_MAT_COUNT &&
                        (mat_flags[(unsigned int)type] & MF_SWITCH))
                        goto switch_dispatch;
                    if (type == PT_WL_FAN) { cell->update_frame = frame_id; update_fan(x, y); continue; }
                    if (type == PT_BOMB) { cell->update_frame = frame_id; update_bomb(x, y); continue; }
                    /* v23: живые/особые типы эталона (свои update вместо заглушки) */
                    if (type == PT_PLNT) { cell->update_frame = frame_id; update_plnt(x, y); continue; }
                    if (type == PT_SEED) { cell->update_frame = frame_id; update_seed_particle(x, y); continue; }
                    if (type == PT_VINE) { cell->update_frame = frame_id; update_vine(x, y); continue; }
                    if (type == PT_YEST) { cell->update_frame = frame_id; update_yest(x, y); continue; }
                    if (type == PT_SING) { cell->update_frame = frame_id; update_sing(x, y); continue; }
                    if (type == PT_WHOL || type == PT_BHOL || type == PT_NWHL || type == PT_NBHL) { cell->update_frame = frame_id; update_whol(x, y); continue; }
                    if (type == PT_VIBR || type == PT_BVBR) { cell->update_frame = frame_id; update_vibr(x, y); continue; }
                    if (type == PT_PCLN || type == PT_PVOD) { cell->update_frame = frame_id; update_pcln(x, y); continue; }
                    if (type == PT_CONV) { cell->update_frame = frame_id; update_conv(x, y); continue; }
                    if (type == PT_CLNE) { cell->update_frame = frame_id; update_clne(x, y); continue; }
                    if (type == PT_SPNG) { cell->update_frame = frame_id; update_spng(x, y); continue; }
                    if (type == PT_WARP) { cell->update_frame = frame_id; update_warp(x, y); continue; }
                    if (type == PT_WIFI) { cell->update_frame = frame_id; update_wifi(x, y); continue; }
                    if (type == PT_BOYL) { cell->update_frame = frame_id; update_boyl(x, y); if ((mat_id_t)cells[y][x].type == PT_BOYL) update_water(x, y); continue; }
                    if (type == PT_GEL) { cell->update_frame = frame_id; update_gel(x, y); continue; }
                    if (type == PT_SOAP) { cell->update_frame = frame_id; update_soap(x, y); continue; }
                    if (type == PT_FOG) { cell->update_frame = frame_id; update_fog(x, y); continue; }
                    if (type == PT_EMP) { cell->update_frame = frame_id; update_emp(x, y); continue; }
                    /* v34: LDTC (линейный детектор-луч) и ETRD (дуги) в сенсоры не входят -
                     * у них своя механика эталона, пока не реализована; идут обычным путём */
                    if (type == PT_PTCT || type == PT_NTCT || type == PT_PSNS || type == PT_TSNS ||
                        type == PT_LSNS || type == PT_VSNS ||
                        type == PT_DTEC) { cell->update_frame = frame_id; update_sensor(x, y); continue; }
                    if (type == PT_BTRY) { cell->update_frame = frame_id; update_btry(x, y); continue; }
                    if (type == PT_GENR) { cell->update_frame = frame_id; update_genr(x, y); continue; }
                    if (type == PT_LAMP) { cell->update_frame = frame_id; update_lamp(x, y); continue; }
                    if (type == PT_ANDG || type == PT_ORG || type == PT_NOTG || type == PT_XORG) { cell->update_frame = frame_id; update_gate(x, y); continue; }
                    if (type == PT_PLSM) { cell->update_frame = frame_id; update_plsm(x, y); continue; }
                    if (type == PT_EXOT) { cell->update_frame = frame_id; update_exot(x, y); continue; }
                    if (type == PT_PRTO) { cell->update_frame = frame_id; update_phot(x, y); continue; } /* PROT - свой update_prot в switch */
                    if (type == PT_BCOL) { cell->update_frame = frame_id; update_bcol(x, y); continue; }
                    if (is_wall(type)) /* стены статичны в этом скелете */
                        continue;

switch_dispatch:
                    cell->update_frame = frame_id;
                    if (cell->life < 0) { /* кулдаун искры на проводнике дотикает */
                        cell->life++;
                        if (cell->life < 0)
                            mark_active(x, y);
                    }
                    switch (type) {
                    case PT_SAND: update_sand(x, y); break;
                    case PT_SNOW: update_snow(x, y); break;
                    case PT_SALT: update_salt(x, y); break;
                    case PT_DUST: update_dust(x, y); break;
                    case PT_STNE: update_sand(x, y); break;
                    case PT_IRON: update_iron(x, y); break; /* твёрдый + коррозия */
                    case PT_URAN: update_uranium(x, y); break;
                    case PT_PLUT: update_plutonium(x, y); break;
                    case PT_GUNP: case PT_NITR: case PT_CLST: case PT_FWRK: case PT_BANG:
                    case PT_PLEX: case PT_C5: case PT_FIRW: case PT_RBDM: case PT_LRBD:
                        update_explosive(x, y); break;
                    case PT_WATR: update_water(x, y); break;
                    case PT_DEUT: update_deut(x, y); break;
                    case PT_PSTN: update_piston(x, y); break;
                    case PT_OIL:  update_oil(x, y);   break;
                    case PT_LAVA: update_lava(x, y);  break;
                    case PT_ACID: update_acid(x, y);  break;
                    case PT_BASE: update_base(x, y);  break;
                    case PT_CAUS: update_caus(x, y);  break;
                    case PT_SLTW: update_sltw(x, y);  break;
                    case PT_GAS:  update_gas_element(x, y); break;
                    case PT_H2:   update_h2(x, y); break;
                    case PT_O2:   update_o2(x, y); break;
                    case PT_CO2:  update_co2(x, y); break;
                    case PT_NBLE: update_nble(x, y); break;
                    case PT_ELEC: update_elec(x, y); break;
                    case PT_BMTL: update_bmtl(x, y); break;
                    case PT_GOLD: update_gold(x, y); break;
                    case PT_BRMT: update_brmt(x, y); break;
                    case PT_CRMC: update_crmc(x, y); break;
                    case PT_THRM: update_thrm(x, y); break;
                    case PT_PTNM: update_ptnm(x, y); break;
                    case PT_LITH: update_lith(x, y); break;
                    case PT_GLAS: update_glas(x, y); break;
                    case PT_QRTZ: case PT_PQRT: update_qrtz(x, y); break;
                    case PT_SLCN: update_slcn(x, y); break;
                    case PT_TUNG: update_tung(x, y); break;
                    case PT_AMTR: update_amtr(x, y); break;
                    case PT_DEST: update_dest(x, y); break;
                    case PT_DMG:  update_dmg(x, y); break;
                    case PT_LIGH: update_ligh(x, y); break;
                    case PT_ANAR: update_anar(x, y); break;
                    case PT_SMKE: update_steam(x, y); break;
                    case PT_FUSE: update_fuse(x, y); break;
                    case PT_DLAY: update_dlay(x, y); break;
                    case PT_EMBR: update_embr(x, y); break;
                    case PT_FRZZ: update_frzz(x, y); break;
                    case PT_FIRE: update_fire(x, y);  break;
                    case PT_WOOD: case PT_COAL: case PT_WAX:
                        update_flammable(x, y); break;
                    case PT_ICEI: update_ice(x, y);   break;
                    case PT_SPRK: update_sprk(x, y);  break;
                    case PT_NEUT: update_neutron(x, y); break;
                    case PT_THDR: update_thunder(x, y); break;
                    case PT_PROT: update_prot(x, y); break;
                    case PT_PHOT: update_phot(x, y); break;
                    default:
                        /* Остальные: горючесть по списку эталона + движение по state. */
                        if ((unsigned int)type < (unsigned int)PT_MAT_COUNT) {
                            int st;
                            /* v33: INSL в эталоне без Update - сам от соседнего тепла
                             * (искры!) не вспыхивает, только FIRE может его поджечь */
                            if (is_flammable_generic(type) && type != PT_INSL) {
                                update_flammable(x, y);
                                if ((mat_id_t)cells[y][x].type != type)
                                    break; /* загорелся - кадр движения пропускаем */
                            }
                            st = mat_table[type].state;
                            if (st == MAT_STATE_POWDER)
                                update_sand(x, y);
                            else if (st == MAT_STATE_LIQUID)
                                update_water(x, y);
                            else if (st == MAT_STATE_GAS)
                                update_gas(x, y);
                        }
                        break;
                    }
                    /* эталон: сначала Update материала, потом температурный переход.
                     * Если частица уехала или превратилась - переход в след. кадр. */
                    if ((mat_id_t)cell->type == type)
                        apply_temp_transition(x, y, type);
                }
            }
        }
    }
}

#ifdef __vita__
/* --- Параллель v19: физика на 2 ядрах, рендер на 3 ---
 * Физика: main(USER_0) - верхняя половина тайлов, worker1(USER_1) - нижняя.
 * Один барьер на кадр, без guard-фаз v18 (они роняли FPS и теряли поршень).
 * Перемещения штампуют update_frame: клетка за границей полос не будет
 * обработана дважды в одном кадре; взрывы у границы в худшем случае
 * перезапишут чужую клетку - приемлемо.
 * Рендер: sim_parallel_range делит строки на 3 части - main + worker1 +
 * worker2(USER_2, только рендер). Недоступно ядро - откат на меньшее число.
 * Диапазоны физики задаём один раз при создании worker1 и НЕ трогаем при
 * создании worker2 (баг v18: нижняя часть экрана оставалась без обработки). */
/* физика v20: чанки тайлов разбирают main+worker1 динамически (PAR_CHUNK_ROWS ниже) */
static SceUID par_go_sema, par_done_sema, par_thread_id;
static SceUID par_go2_sema, par_done2_sema, par_thread_id2;
static int par_worker_ready, par_worker_tried, par_worker2_ready;
#define PAR_CHUNK_ROWS 2 /* тайловых строк в чанке: воркеры разбирают их динамически */
static volatile int par_chunk_next;
static int par_nchunks;
static void par_physics_chunks(void)
{
    for (;;) {
        int c = __sync_fetch_and_add(&par_chunk_next, 1);
        int lo, hi;
        if (c >= par_nchunks)
            break;
        lo = c * PAR_CHUNK_ROWS;
        hi = lo + PAR_CHUNK_ROWS;
        if (hi > TILE_ROWS)
            hi = TILE_ROWS;
        thermal_tiles(lo, hi); /* тепло этих тайлов - в том же проходе: один барьер на кадр */
        process_tiles(lo, hi);
    }
}
static void (*par_fn)(int, int, void *);
static void *par_ctx;
static int par_range_mid, par_range_hi;
static int par_range2_lo, par_range2_hi;

static int par_thread_entry(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    for (;;) {
        sceKernelWaitSema(par_go_sema, 1, NULL);
        if (par_fn)
            par_fn(par_range_mid, par_range_hi, par_ctx);
        else
            par_physics_chunks();
        sceKernelSignalSema(par_done_sema, 1);
    }
    return 0;
}

static int par_thread_entry2(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    for (;;) {
        sceKernelWaitSema(par_go2_sema, 1, NULL);
        if (par_fn)
            par_fn(par_range2_lo, par_range2_hi, par_ctx);
        else
            par_physics_chunks();
        sceKernelSignalSema(par_done2_sema, 1);
    }
    return 0;
}

static void par_start_worker(void)
{
    /* main-поток - на USER_0, worker1 на USER_1, worker2 на USER_2 */
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(),
                                         (int)SCE_KERNEL_CPU_MASK_USER_0);
    par_go_sema = sceKernelCreateSema("pt-par-go", 0, 0, 1, NULL);
    par_done_sema = sceKernelCreateSema("pt-par-done", 0, 0, 1, NULL);
    par_go2_sema = sceKernelCreateSema("pt-par-go2", 0, 0, 1, NULL);
    par_done2_sema = sceKernelCreateSema("pt-par-done2", 0, 0, 1, NULL);
    if (par_go_sema < 0 || par_done_sema < 0)
        return;
    par_thread_id = sceKernelCreateThread("pt-sim-worker", par_thread_entry,
                                          0x10000100, 0x10000, 0,
                                          (int)SCE_KERNEL_CPU_MASK_USER_1, NULL); /* ядро 1: физика */
    if (par_thread_id < 0)
        return;
    if (sceKernelStartThread(par_thread_id, 0, NULL) < 0)
        return;
    par_worker_ready = 1;
    if (par_go2_sema < 0 || par_done2_sema < 0)
        return;
    par_thread_id2 = sceKernelCreateThread("pt-render-worker", par_thread_entry2,
                                           0x10000100, 0x10000, 0,
                                           (int)SCE_KERNEL_CPU_MASK_USER_2, NULL); /* ядро 2: рендер */
    if (par_thread_id2 < 0)
        return;
    if (sceKernelStartThread(par_thread_id2, 0, NULL) < 0)
        return;
    par_worker2_ready = 1;
}
#endif

/* fn(lo,hi,ctx): Vita - main + worker1 (+worker2, если есть) по третям/половинам; хост - последовательно. */
void sim_parallel_range(int lo, int hi, void (*fn)(int, int, void *), void *ctx)
{
#ifdef __vita__
    if (par_worker_ready && fn && hi - lo > 1) {
        par_fn = fn;
        par_ctx = ctx;
        if (par_worker2_ready) {
            int m1 = lo + (hi - lo) / 3;
            int m2 = lo + 2 * (hi - lo) / 3;
            par_range_mid = m1;
            par_range_hi = m2;
            par_range2_lo = m2;
            par_range2_hi = hi;
            sceKernelSignalSema(par_go_sema, 1);
            sceKernelSignalSema(par_go2_sema, 1);
            fn(lo, m1, ctx);
            sceKernelWaitSema(par_done_sema, 1, NULL);
            sceKernelWaitSema(par_done2_sema, 1, NULL);
        } else {
            int mid = (lo + hi) / 2;
            par_range_mid = mid;
            par_range_hi = hi;
            sceKernelSignalSema(par_go_sema, 1);
            fn(lo, mid, ctx);
            sceKernelWaitSema(par_done_sema, 1, NULL);
        }
        par_fn = NULL;
        return;
    }
#endif
    fn(lo, hi, ctx);
}

void sim_step(void)
{
    build_mat_flags();
    if (++frame_id == 0) { /* переполнение 16-бит счётчика кадров: сброс штампов */
        int y, xi;
        for (y = 0; y < SIM_HEIGHT; y++)
            for (xi = 0; xi < SIM_WIDTH; xi++)
                cells[y][xi].update_frame = 0;
        frame_id = 1;
    }

    /* Этот кадр обрабатываем тайлы, помеченные в прошлом; метки копим заново. */
    memcpy(tile_active, tile_next, sizeof(tile_next));
    memset(tile_next, 0, sizeof(tile_next));
    pressure_step(); /* диффузия/затухание pv (потоки дальше только читают) */
    engines_step(); /* v27: коленвалы до физики - их клетки не трогает update_piston */

#ifdef __vita__
    int any_active = 0;
    { int ai; for (ai = 0; ai < TILE_ROWS * TILE_COLS; ai++) if (((const uint8_t *)tile_active)[ai]) { any_active = 1; break; } }
    if (!par_worker_tried) {
        par_worker_tried = 1;
        par_start_worker();
    }
    if (par_worker_ready && any_active) {
        /* физика v22: main + worker1 + worker2 разбирают чанки; в каждом чанке
         * сначала тепло тайлов, потом обновление (par_physics_chunks) - один
         * барьер вместо двух (раньше thermal был отдельной фазой) */
        memset(tile_thermal_next, 0, sizeof(tile_thermal_next));
        par_chunk_next = 0;
        par_nchunks = (TILE_ROWS + PAR_CHUNK_ROWS - 1) / PAR_CHUNK_ROWS;
        sceKernelSignalSema(par_go_sema, 1);
        if (par_worker2_ready)
            sceKernelSignalSema(par_go2_sema, 1);
        par_physics_chunks();
        sceKernelWaitSema(par_done_sema, 1, NULL);
        if (par_worker2_ready)
            sceKernelWaitSema(par_done2_sema, 1, NULL);
        memcpy(tile_thermal, tile_thermal_next, sizeof(tile_thermal));
        gol_step();
        wireless_rotate();
        return;
    }
#endif
    thermal_step();  /* источники тепла/давления + теплопроводность по активным тайлам */
    process_tiles(0, TILE_ROWS);
    gol_step();
    wireless_rotate();
}
