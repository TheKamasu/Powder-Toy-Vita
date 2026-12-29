#ifndef SIM_H
#define SIM_H

#include "materials.h"

/* Сетка 1:1 с экраном PS Vita (960x544), как задано в ТЗ. */
#define SIM_WIDTH  960
#define SIM_HEIGHT 544
#define SIM_TILE_SHIFT 3
#define SIM_TILE_ROWS (SIM_HEIGHT >> SIM_TILE_SHIFT)

typedef struct {
    uint16_t type;         /* mat_id_t; PT_NONE = пустая клетка */
    int16_t  life;         /* FIRE/SPRK/SMKE: обратный отсчёт; у взрывчатых - фитиль (0 = не подожжён) */
    int8_t   vx, vy;       /* скорость; используется только у NEUT */
    uint16_t ctype;        /* SPRK на проводнике: исходный материал (PT_NONE = нет) */
    uint16_t update_frame; /* младшие 16 бит frame_id; защита от двойного хода. Клетка = 10 байт. */
} sim_cell_t;

void sim_init(void);   /* пустая сетка, сброс генератора случайных чисел */
void sim_clear(void);  /* все клетки -> PT_NONE */

/* Пресеты-сцены v26 (вызывающий делает sim_snapshot() перед загрузкой). */
enum {
    SIM_PRESET_HOUSE = 0, /* домик с камином */
    SIM_PRESET_FLAT,      /* квартира, которую можно сжечь */
    SIM_PRESET_NPP,       /* мини АЭС */
    SIM_PRESET_STEAM,     /* паровой двигатель с поршнями */
    SIM_PRESET_ICE,       /* бензиновый двигатель внутреннего сгорания */
    SIM_PRESET_RIFLE,     /* винтовка: порох в стволе, пуля, мишени */
    SIM_PRESET_COMP,      /* v35: компьютер 2x2 (умножение искрой-кнопками) */
    SIM_PRESET_4CYL,      /* v37: четырёхцилиндровый мотор с клапанами и карбюратором */
    SIM_PRESET_COUNT
};
void sim_preset(int id);

/*
 * Один шаг симуляции. Обход сверху вниз, направление по X чередуется
 * каждый кадр (ТЗ: "сверху вниз, справа налево (или чередование)").
 *
 * Реализованы: PT_NONE/стены (CAT_WALLS - статичные), порошки SAND, SNOW
 * (тает у огня), SALT (растворяется в воде), DUST (сносится вбок), STNE;
 * жидкости WATR, OIL (горючая, всплывает), LAVA (остывает в STNE в воде),
 * ACID (разъедает); газы GAS, SMKE (пар/дым); FIRE поджигает WOOD/COAL/WAX,
 * SPRK бежит по проводникам METL/IRON/GOLD; взрывчатка с фитилями и цепными
 * реакциями GUNP, NITR, CLST, BANG(TNT), FWRK; радиоактивка URAN/PLUT
 * испускают NEUT, нейтрон делится с ураном и взрывает плутоний. Это всё ещё
 * упрощённый клеточный автомат, а не физика TPT; остальные enum статичны.
 */
void sim_step(void);

/* Кисть-круг радиуса radius вокруг (cx, cy). PT_NONE стирает. */
void sim_paint_circle(int cx, int cy, int radius, mat_id_t mat);
void sim_paint_square(int cx, int cy, int radius, mat_id_t mat);
void sim_paint_line(int x0, int y0, int x1, int y1, int radius, mat_id_t mat);

/* Доступ к сетке для рендера: индекс y * SIM_WIDTH + x. */
const sim_cell_t *sim_grid(void);
int                sim_debug_temp(int x, int y); /* temp_grid клетки в 0.1C */
const int16_t     *sim_temp_data(void); /* плоский temp_grid для рендера */
const uint8_t     *sim_tile_dirty(void); /* SIM_TILE_ROWS флагов: строки тайлов менялись с прошлого рендера */
void               sim_clear_tile_dirty(void);
int                sim_debug_pv(int x, int y); /* pv_grid клетки */
void             sim_debug_set_temp(int x, int y, int t); /* тест-хук */
void             sim_debug_set_pv(int x, int y, int p);   /* тест-хук */
void             sim_snapshot(void); /* снимок сетки для отмены */
void             sim_undo(void);     /* откат к последнему снимку */
int              sim_undo_count(void); /* глубина стека снимков (диагностика) */
int              sim_ensure_data_dir(void); /* Vita: mkdir ux0:data/ptvita */
int              sim_save_slot(int slot);   /* слоты 0..3: ux0:data/ptvita/slotN.sav; 1 = ок */
int              sim_load_slot(int slot);
int              sim_slot_exists(int slot);
int              sim_slot_delete(int slot);
sim_cell_t       *sim_grid_mut(void);
uint32_t         sim_change_counter(void); /* растёт при любом изменении сетки (пропуск неизменённого кадра рендером) */
/* fn(lo,hi,ctx) двумя ядрами по половинам диапазона (на хосте - последовательно). */
void             sim_parallel_range(int lo, int hi, void (*fn)(int, int, void *), void *ctx);

#endif /* SIM_H */
