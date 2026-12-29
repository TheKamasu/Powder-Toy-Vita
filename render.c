#include "render.h"

#include "sim.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

/*
 * Прямой вывод в фреймбуфер SceDisplay (без vitaGL): два CDRAM-буфера
 * 960x544 A8B8G8R8, флип - sceDisplaySetFrameBuf по vblank.
 *
 * Кадр сначала собирается в RAM (ram_fb): конвертация сетки - одна
 * 32-бит запись на клетку в кэшируемую память, оверлей/меню - тоже туда.
 * Потом один memcpy в дисплейный CDRAM-буфер. Прямые байтовые записи
 * put_px в CDRAM (v9) оказались очень медленными, плюс v9 ещё копировал
 * снапшот сетки (memcmp+memcpy 6 МБ) каждый кадр - отсюда ~2 FPS.
 * Сверху вниз, без переворота Y: у фреймбуфера начало координат слева
 * сверху, как в sim (v9 оставил флип от GL-текстуры - было вверх ногами).
 * Стадии conv/copy таймятся в лог (ms_conv_x1000 / ms_copy_x1000).
 * v11: конвертируются и копируются только dirty-строки (row_copy держит
 * строку до попадания в ОБА дисплейных буфера), меню кэшируется, а при
 * неизменённой сетке (sim_change_counter) сканирование пропускается.
 */

#include <psp2/display.h>
#include <psp2/kernel/sysmem.h>

static uint32_t *ram_fb; /* кадр в RAM, цель конвертации и put_px */
static uint32_t col32[PT_MAT_COUNT]; /* цвет материала под A8B8G8R8 (LE: R,G,B,A) */
static unsigned char *prev_types; /* packed type прошлого кадра (dirty-детект строк) */
static unsigned char *prev_band;  /* полоса нагрева для свечения металлов (dirty по температуре) */
static unsigned char glow_lut[PT_MAT_COUNT]; /* glow_type предрасчётом: switch на клетку дорог */
static int glow_lut_ready;
static unsigned char *row_dirty;  /* SIM_HEIGHT байт: строка изменилась в этом кадре */
static unsigned char *row_copy;   /* SIM_HEIGHT байт: счётчик копий строки в оба буфера */
static uint32_t last_change;
static int conv_valid;
static int conv_panel_visible = 1;
static int panel_rows_touched;
static int panel_dirty_copy;
static int panel_cache_valid;
static int panel_cache_cat, panel_cache_mat, panel_cache_extra;
static int overlay_enabled = 1;
static int panel_saves_mask, panel_opt_brush, panel_opt_speed = 1, panel_opt_fps = 1;
static int panel_opt_shape;
static int view_zoom = 1, view_cx, view_cy, view_force;

void render_set_overlay_enabled(int on) { overlay_enabled = on; }

void render_set_panel_data(int saves_mask, int brush_idx, int sim_speed, int fps_on, int brush_shape)
{
    panel_saves_mask = saves_mask;
    panel_opt_brush = brush_idx;
    panel_opt_speed = sim_speed;
    panel_opt_fps = fps_on;
    panel_opt_shape = brush_shape;
}

void render_set_view(int zoom, int cx, int cy)
{
    if (zoom != view_zoom || cx != view_cx || cy != view_cy) {
        view_zoom = zoom; view_cx = cx; view_cy = cy;
        view_force = 1; /* вид сменился: prev_* непригодны, полная переконвертация */
    }
}

static int panel_extra_key(void)
{
    return (panel_saves_mask & 15) | (panel_opt_brush << 4) |
           (panel_opt_speed << 10) | (panel_opt_fps << 14) |
           (panel_opt_shape << 16);
}

static SceDisplayFrameBuf fb[2];
static SceUID fb_uid[2];
static void *fb_base[2];
static int back_idx; /* буфер, в который рисуем сейчас */

/* --- Оверлей: FPS и имя материала программным 3x5 шрифтом во фреймбуфер --- */

static int overlay_fps;
static const char *overlay_name;
static const char *overlay_hint1;
static const char *overlay_hint2;

void render_set_hints(const char *h1, const char *h2)
{
    overlay_hint1 = h1;
    overlay_hint2 = h2;
}

void render_set_overlay(int fps, const char *mat_name)
{
    overlay_fps = fps;
    overlay_name = mat_name;
}

static void glyph_rows(char c, unsigned char r[5])
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    switch (c) {
    case 'A': r[0]=0x2; r[1]=0x5; r[2]=0x7; r[3]=0x5; r[4]=0x5; break;
    case 'B': r[0]=0x6; r[1]=0x5; r[2]=0x6; r[3]=0x5; r[4]=0x6; break;
    case 'C': r[0]=0x3; r[1]=0x4; r[2]=0x4; r[3]=0x4; r[4]=0x3; break;
    case 'D': r[0]=0x6; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x6; break;
    case 'E': r[0]=0x7; r[1]=0x4; r[2]=0x6; r[3]=0x4; r[4]=0x7; break;
    case 'F': r[0]=0x7; r[1]=0x4; r[2]=0x6; r[3]=0x4; r[4]=0x4; break;
    case 'G': r[0]=0x3; r[1]=0x4; r[2]=0x5; r[3]=0x5; r[4]=0x3; break;
    case 'H': r[0]=0x5; r[1]=0x5; r[2]=0x7; r[3]=0x5; r[4]=0x5; break;
    case 'I': r[0]=0x7; r[1]=0x2; r[2]=0x2; r[3]=0x2; r[4]=0x7; break;
    case 'J': r[0]=0x3; r[1]=0x1; r[2]=0x1; r[3]=0x5; r[4]=0x2; break;
    case 'K': r[0]=0x5; r[1]=0x6; r[2]=0x4; r[3]=0x6; r[4]=0x5; break;
    case 'L': r[0]=0x4; r[1]=0x4; r[2]=0x4; r[3]=0x4; r[4]=0x7; break;
    case 'M': r[0]=0x5; r[1]=0x7; r[2]=0x5; r[3]=0x5; r[4]=0x5; break;
    case 'N': r[0]=0x6; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x5; break;
    case 'O': r[0]=0x2; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x2; break;
    case 'P': r[0]=0x6; r[1]=0x5; r[2]=0x6; r[3]=0x4; r[4]=0x4; break;
    case 'Q': r[0]=0x2; r[1]=0x5; r[2]=0x5; r[3]=0x6; r[4]=0x3; break;
    case 'R': r[0]=0x6; r[1]=0x5; r[2]=0x6; r[3]=0x5; r[4]=0x5; break;
    case 'S': r[0]=0x3; r[1]=0x4; r[2]=0x2; r[3]=0x1; r[4]=0x6; break;
    case 'T': r[0]=0x7; r[1]=0x2; r[2]=0x2; r[3]=0x2; r[4]=0x2; break;
    case 'U': r[0]=0x5; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x7; break;
    case 'V': r[0]=0x5; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x2; break;
    case 'W': r[0]=0x5; r[1]=0x5; r[2]=0x5; r[3]=0x7; r[4]=0x5; break;
    case 'X': r[0]=0x5; r[1]=0x5; r[2]=0x2; r[3]=0x5; r[4]=0x5; break;
    case 'Y': r[0]=0x5; r[1]=0x5; r[2]=0x2; r[3]=0x2; r[4]=0x2; break;
    case 'Z': r[0]=0x7; r[1]=0x1; r[2]=0x2; r[3]=0x4; r[4]=0x7; break;
    case '0': r[0]=0x7; r[1]=0x5; r[2]=0x5; r[3]=0x5; r[4]=0x7; break;
    case '1': r[0]=0x2; r[1]=0x6; r[2]=0x2; r[3]=0x2; r[4]=0x7; break;
    case '2': r[0]=0x6; r[1]=0x1; r[2]=0x2; r[3]=0x4; r[4]=0x7; break;
    case '3': r[0]=0x6; r[1]=0x1; r[2]=0x2; r[3]=0x1; r[4]=0x6; break;
    case '4': r[0]=0x5; r[1]=0x5; r[2]=0x7; r[3]=0x1; r[4]=0x1; break;
    case '5': r[0]=0x7; r[1]=0x4; r[2]=0x6; r[3]=0x1; r[4]=0x6; break;
    case '6': r[0]=0x3; r[1]=0x4; r[2]=0x6; r[3]=0x5; r[4]=0x2; break;
    case '7': r[0]=0x7; r[1]=0x1; r[2]=0x2; r[3]=0x2; r[4]=0x2; break;
    case '8': r[0]=0x2; r[1]=0x5; r[2]=0x2; r[3]=0x5; r[4]=0x2; break;
    case '9': r[0]=0x2; r[1]=0x5; r[2]=0x3; r[3]=0x1; r[4]=0x6; break;
    case '-': r[0]=0; r[1]=0; r[2]=0x7; r[3]=0; r[4]=0; break;
    case '.': r[0]=0; r[1]=0; r[2]=0; r[3]=0; r[4]=0x2; break;
    case '/': r[0]=0x1; r[1]=0x1; r[2]=0x2; r[3]=0x4; r[4]=0x4; break;
    case ':': r[0]=0; r[1]=0x2; r[2]=0; r[3]=0x2; r[4]=0; break;
    default:  r[0]=0; r[1]=0; r[2]=0; r[3]=0; r[4]=0; break;
    }
}

static void put_px(int sx, int sy, unsigned char r, unsigned char g, unsigned char b)
{
    if ((unsigned int)sx >= (unsigned int)SIM_WIDTH ||
        (unsigned int)sy >= (unsigned int)SIM_HEIGHT)
        return;
    /* Одна 32-бит запись в RAM-буфер; Y не переворачиваем. */
    ram_fb[(size_t)sy * SIM_WIDTH + (size_t)sx] =
        0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static void draw_text(int x, int y, const char *txt, int scale,
                      unsigned char tr, unsigned char tg, unsigned char tb)
{
    int cx = x;
    const char *s;
    for (s = txt; *s; s++) {
        unsigned char rows[5];
        int ry, rx, dy, dx;
        glyph_rows(*s, rows);
        for (ry = 0; ry < 5; ry++)
            for (rx = 0; rx < 3; rx++) {
                if (!(rows[ry] & (unsigned char)(1u << (2 - rx))))
                    continue;
                for (dy = 0; dy < scale; dy++)
                    for (dx = 0; dx < scale; dx++)
                        put_px(cx + rx * scale + dx, y + ry * scale + dy, tr, tg, tb);
            }
        cx += 4 * scale;
    }
}

static int text_width(const char *txt, int scale)
{
    int n = 0;
    if (!txt)
        return 0;
    while (txt[n])
        n++;
    return n ? n * 4 * scale - scale : 0;
}

static void draw_ui_panel(void);

static void draw_overlay(void)
{
    char buf[24];
    const char *name = overlay_name ? overlay_name : "";
    int fps = overlay_fps;
    int w, x, y;
    if (fps < 0)
        fps = 0;
    if (fps > 999)
        fps = 999;
    snprintf(buf, sizeof(buf), "FPS %d", fps);
    w = text_width(buf, 2);
    if (overlay_enabled) {
    if (text_width(name, 2) > w)
        w = text_width(name, 2);
    for (y = 4; y < 36; y++)
        for (x = 4; x < 12 + w; x++)
            put_px(x, y, 8, 8, 8);
    draw_text(8, 7, buf, 2, 255, 255, 255);
    if (name[0])
        draw_text(8, 20, name, 2, 255, 255, 255);
    }
    if ((overlay_hint1 && overlay_hint1[0]) || (overlay_hint2 && overlay_hint2[0])) {
        int hw = 0, hy;
        if (overlay_hint1 && text_width(overlay_hint1, 1) > hw)
            hw = text_width(overlay_hint1, 1);
        if (overlay_hint2 && text_width(overlay_hint2, 1) > hw)
            hw = text_width(overlay_hint2, 1);
        for (hy = 39; hy < 56; hy++)
            for (x = 4; x < 12 + hw; x++)
                put_px(x, hy, 8, 8, 8);
        if (overlay_hint1 && overlay_hint1[0])
            draw_text(8, 40, overlay_hint1, 1, 200, 220, 255);
        if (overlay_hint2 && overlay_hint2[0])
            draw_text(8, 48, overlay_hint2, 1, 200, 220, 255);
    }
    draw_ui_panel();
}

/* --- Нижнее меню как в TPT: вкладки категорий + сетка элементов --- */

#define UI_ELEMS_Y0 450
#define UI_CELL_W   56
#define UI_CELL_H   18
#define UI_PITCH_X  58
#define UI_PITCH_Y  20
#define UI_COLS     16
#define UI_TABS_Y   512
#define UI_TAB_H    28

static int ui_category;
static int ui_material;
static int ui_panel_visible = 1;

void render_set_ui(int category, int material, int panel_visible)
{
    ui_category = category;
    ui_material = material;
    ui_panel_visible = panel_visible;
}

static const char *const cat_names[CAT_COUNT + 3] = {
    "WALLS", "ELEC", "POWERED", "SENSOR", "FORCE", "EXPLOSIVE", "GAS",
    "LIQUID", "POWDER", "SOLID", "NUCLEAR", "SPECIAL", "LIFE",
    "SAVES", "SETUP", "PRESETS"
};

static int cat_count(int cat)
{
    int i, n = 0;
    for (i = 0; i < PT_MAT_COUNT; i++)
        if (mat_table[i].category == cat)
            n++;
    return n;
}

static int cat_nth(int cat, int idx)
{
    int i, n = 0;
    for (i = 0; i < PT_MAT_COUNT; i++) {
        if (mat_table[i].category != cat)
            continue;
        if (n == idx)
            return i;
        n++;
    }
    return PT_NONE;
}

static void fill_rect(int x0, int y0, int x1, int y1,
                      unsigned char r, unsigned char g, unsigned char b)
{
    /* Ряды по одному цвету: 32-бит записи в RAM вместо put_px на пиксель. */
    uint32_t c = 0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
    int x, y, n;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 >= SIM_WIDTH)
        x1 = SIM_WIDTH - 1;
    if (y1 >= SIM_HEIGHT)
        y1 = SIM_HEIGHT - 1;
    if (x1 < x0 || y1 < y0)
        return;
    n = x1 - x0 + 1;
    for (y = y0; y <= y1; y++) {
        uint32_t *row = ram_fb + (size_t)y * SIM_WIDTH + x0;
        for (x = 0; x < n; x++)
            row[x] = c;
    }
}


static void draw_button(int x, int y, int w, int h, unsigned char bg, const char *t1, const char *t2)
{
    fill_rect(x, y, x + w - 1, y + h - 1, bg, bg, bg);
    if (t1 && t1[0])
        draw_text(x + 8, y + 4, t1, 2, 220, 220, 220);
    if (t2 && t2[0]) {
        if (h >= 24)
            draw_text(x + 8, y + h - 9, t2, 1, 170, 170, 170);
        else
            draw_text(x + w - 72, y + 6, t2, 1, 170, 170, 170);
    }
}

static void draw_saves_page(void)
{
    int i;
    for (i = 0; i < 4; i++) {
        int col = i % 2, row = i / 2;
        int x = col ? 484 : 4;
        int y = row ? 483 : 452;
        int filled = (panel_saves_mask >> i) & 1;
        char b1[24];
        snprintf(b1, sizeof(b1), "SLOT %d: %s", i + 1, filled ? "SAVED" : "EMPTY");
        draw_button(x, y, 472, 27, (unsigned char)(filled ? 78 : 52), b1,
                    filled ? "TAP = LOAD" : "TAP = SAVE");
        fill_rect(x + 354, y, x + 471, y + 26, 40, 40, 40); /* зона удаления */
        draw_text(x + 362, y + 9, "DEL", 1, 255, 150, 150);
    }
}

static void draw_setup_page(void)
{
    char b[32];
    { static const char *const shn[3] = { "CIRCLE", "SQUARE", "LINE" };
      snprintf(b, sizeof(b), "BRUSH: %d", panel_opt_brush + 1);
      draw_button(4, 450, 472, 18, 52, b, "TAP");
      snprintf(b, sizeof(b), "SHAPE: %s", shn[panel_opt_shape < 0 || panel_opt_shape > 2 ? 0 : panel_opt_shape]);
      draw_button(484, 450, 472, 18, 52, b, "TAP"); }
    snprintf(b, sizeof(b), "SPEED: %dX", panel_opt_speed);
    draw_button(4, 470, 472, 18, 52, b, "TAP");
    draw_button(484, 470, 472, 18, 52, panel_opt_fps ? "FPS: ON" : "FPS: OFF", "TAP");
    draw_button(4, 490, 472, 18, 64, "UNDO", "TAP");
    draw_button(484, 490, 472, 18, 64, "CLEAR", "TAP");
}

static void draw_presets_page(void)
{
    /* Пресеты: сетка 3x3 (v35 - добавлен COMPUTER 2X2). */
    static const char *const names[8] = {
        "HOUSE", "FLAT - BURN IT!", "MINI ATOMIC PLANT", "STEAM ENGINE",
        "GAS ENGINE", "RIFLE", "COMPUTER 2X2", "ENGINE 4-CYL"
    };
    int i;
    for (i = 0; i < 8; i++) {
        int col = i % 3, row = i / 3;
        int x = 4 + col * 324;
        int y = 452 + row * 19;
        draw_button(x, y, 312, 17, 78, names[i], "TAP = LOAD");
    }
}

static void draw_ui_panel(void)
{
    int cat, idx, count;
    if (!ui_panel_visible) {
        panel_cache_valid = 0;
        panel_dirty_copy = 0;
        return;
    }
    if (panel_cache_valid && panel_cache_cat == ui_category &&
        panel_cache_mat == ui_material && panel_cache_extra == panel_extra_key() && !panel_rows_touched) {
        panel_dirty_copy = 0;
        return; /* панель уже целиком в ram_fb, в буферы её дожмёт row_copy */
    }
    panel_dirty_copy = 1;
    panel_cache_valid = 1;
    panel_cache_cat = ui_category;
    panel_cache_mat = ui_material;
    panel_cache_extra = panel_extra_key();
    fill_rect(0, UI_PANEL_Y, SIM_WIDTH - 1, SIM_HEIGHT - 1, 24, 24, 24);
    if (ui_category == CAT_COUNT) {
        draw_saves_page();
    } else if (ui_category == CAT_COUNT + 1) {
        draw_setup_page();
    } else if (ui_category == CAT_COUNT + 2) {
        draw_presets_page();
    } else {
    /* сетка элементов текущей категории: цветной квадратик + имя */
    count = cat_count(ui_category);
    for (idx = 0; idx < count; idx++) {
        int mat = cat_nth(ui_category, idx);
        int row = idx / UI_COLS, col = idx % UI_COLS;
        int x = 4 + col * UI_PITCH_X;
        int y = UI_ELEMS_Y0 + row * UI_PITCH_Y;
        int sel = (mat == ui_material);
        unsigned char bg = sel ? 210 : 52;
        unsigned char tc = sel ? 0 : 200;
        uint32_t colr = mat_table[mat].color;
        const char *nm = mat_table[mat].name;
        char buf[16];
        int k;
        fill_rect(x, y, x + UI_CELL_W - 1, y + UI_CELL_H - 1, bg, bg, bg);
        fill_rect(x + 2, y + 3, x + 11, y + 14,
                  (unsigned char)((colr >> 16) & 0xFFu),
                  (unsigned char)((colr >> 8) & 0xFFu),
                  (unsigned char)(colr & 0xFFu));
        for (k = 0; k < 10 && nm[k]; k++)
            buf[k] = nm[k];
        buf[k] = '\0';
        draw_text(x + 15, y + 6, buf, 1, tc, tc, tc);
    }
    }
    /* вкладки категорий */
    {
        int x = 4;
        for (cat = 0; cat < CAT_COUNT + 3; cat++) {
            const char *nm = cat_names[cat];
            int tw = text_width(nm, 2) + 14;
            int sel = (cat == ui_category);
            unsigned char bg = sel ? 190 : 40;
            unsigned char tc = sel ? 0 : 170;
            fill_rect(x, UI_TABS_Y, x + tw - 1, UI_TABS_Y + UI_TAB_H - 1, bg, bg, bg);
            draw_text(x + 8, UI_TABS_Y + 9, nm, 2, tc, tc, tc);
            x += tw + 2;
        }
    }
}

int ui_hit(int sx, int sy, int cur_cat, int cur_mat, int *out_cat, int *out_mat)
{
    if (sy >= UI_TABS_Y) {
        int x = 4, cat;
        for (cat = 0; cat < CAT_COUNT + 3; cat++) {
            int tw = text_width(cat_names[cat], 2) + 14;
            if (sx >= x && sx < x + tw) {
                *out_cat = cat;
                *out_mat = (cat >= CAT_COUNT) ? -1
                             : (cat == cur_cat) ? cur_mat : cat_nth(cat, 0);
                return 1;
            }
            x += tw + 2;
        }
        return 0;
    }
    if (cur_cat >= CAT_COUNT && sy >= UI_PANEL_Y && sy < UI_TABS_Y) {
        if (cur_cat == CAT_COUNT) { /* SAVES: слот; правый край кнопки - удаление */
            int row, col, slot, bx;
            if (sy < 452 || (sy > 478 && sy < 483))
                return 0;
            row = (sy >= 483) ? 1 : 0;
            col = (sx >= 484) ? 1 : 0;
            slot = row * 2 + col;
            bx = col ? 484 : 4;
            *out_cat = cur_cat;
            *out_mat = slot | ((sx >= bx + 354) ? 16 : 0);
            return 1;
        }
        if (cur_cat == CAT_COUNT + 2) { /* PRESETS: сетка 3x3, действия 50..56 */
            int row, col;
            if (sy < 452 || sy >= 452 + 3 * 19)
                return 0;
            row = (sy - 452) / 19;
            if ((sy - 452) % 19 >= 17)
                return 0;
            if (sx < 4 || sx >= 4 + 3 * 324)
                return 0;
            col = (sx - 4) / 324;
            if ((sx - 4) % 324 >= 312)
                return 0;
            *out_cat = cur_cat;
            *out_mat = 50 + row * 3 + col;
            return 1;
        }
        { /* SETUP: 40 кисть, 41 скорость, 42 FPS, 43 undo, 44 clear */
            int row = (sy - UI_ELEMS_Y0) / UI_PITCH_Y;
            if (row < 0 || row > 2 || (sy - UI_ELEMS_Y0) % UI_PITCH_Y >= UI_CELL_H)
                return 0;
            *out_cat = cur_cat;
            if (row == 0)
                *out_mat = (sx < 480) ? 40 : 45; /* 40 размер кисти, 45 её форма */
            else if (row == 1)
                *out_mat = (sx < 480) ? 41 : 42;
            else
                *out_mat = (sx < 480) ? 43 : 44;
            return 1;
        }
    }
    if (sy >= UI_PANEL_Y && sy >= UI_ELEMS_Y0 && sx >= 4) {
        int col = (sx - 4) / UI_PITCH_X;
        int row = (sy - UI_ELEMS_Y0) / UI_PITCH_Y;
        int idx;
        if (col >= UI_COLS || (sx - 4) % UI_PITCH_X >= UI_CELL_W)
            return 0;
        if (row > 2 || (sy - UI_ELEMS_Y0) % UI_PITCH_Y >= UI_CELL_H)
            return 0;
        idx = row * UI_COLS + col;
        if (idx >= cat_count(cur_cat))
            return 0;
        *out_cat = cur_cat;
        *out_mat = cat_nth(cur_cat, idx);
        return 1;
    }
    return 0;
}

/* --- Инициализация и кадр: двойной фреймбуфер SceDisplay --- */

int render_init(void)
{
    int i;
    size_t fb_size = (size_t)SIM_WIDTH * SIM_HEIGHT * 4u;

    for (i = 0; i < PT_MAT_COUNT; i++) {
        uint32_t c = mat_table[i].color; /* 0xRRGGBB */
        col32[i] = 0xFF000000u | ((c & 0xFFu) << 16) | (c & 0xFF00u) | ((c >> 16) & 0xFFu);
    }

    ram_fb = (uint32_t *)malloc(fb_size);
    prev_types = (unsigned char *)malloc((size_t)SIM_WIDTH * SIM_HEIGHT);
    prev_band = (unsigned char *)malloc((size_t)SIM_WIDTH * SIM_HEIGHT);
    row_dirty = (unsigned char *)malloc(SIM_HEIGHT);
    row_copy = (unsigned char *)malloc(SIM_HEIGHT);
    if (!ram_fb || !prev_types || !prev_band || !row_dirty || !row_copy) {
        free(ram_fb);
        free(prev_types);
        free(prev_band);
        free(row_dirty);
        free(row_copy);
        ram_fb = NULL;
        prev_types = NULL;
        prev_band = NULL;
        row_dirty = NULL;
        row_copy = NULL;
        return -1;
    }
    memset(row_copy, 0, SIM_HEIGHT);
    memset(prev_band, 0, (size_t)SIM_WIDTH * SIM_HEIGHT);

    for (i = 0; i < 2; i++) {
        /* Фреймбуфер дисплея обязан лежать в физически непрерывной памяти:
         * USER_RW_UNCACHE отвергается sceDisplaySetFrameBuf с
         * SCE_KERNEL_ERROR_VARANGE_IS_NOT_PHYSICAL_CONTINUOUS (0x80024003),
         * а CDRAM-блоки непрерывны по построению (vitadump/HENkaku
         * graphics.c, h-encore2 stage2, FTPVita). */
        SceKernelAllocMemBlockOpt opt;
        memset(&opt, 0, sizeof(opt));
        opt.size = sizeof(opt);
        opt.attr = 0x00000004;
        opt.alignment = 256 * 1024;
        fb_uid[i] = sceKernelAllocMemBlock("pt-fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                           2u * 1024u * 1024u, &opt);
        pt_log("fb_alloc", (long)fb_uid[i]);
        if (fb_uid[i] < 0)
            return -1;
        if (sceKernelGetMemBlockBase(fb_uid[i], &fb_base[i]) != 0) {
            pt_log("fb_base_fail", i);
            return -1;
        }
        memset(fb_base[i], 0, fb_size);
        fb[i].size = sizeof(SceDisplayFrameBuf);
        fb[i].base = fb_base[i];
        fb[i].pitch = SIM_WIDTH;
        fb[i].pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
        fb[i].width = SIM_WIDTH;
        fb[i].height = SIM_HEIGHT;
    }

    back_idx = 1;

    pt_log("before_first_flip", 0);
    sceDisplayWaitVblankStart();
    {
        int r = sceDisplaySetFrameBuf(&fb[0], SCE_DISPLAY_SETBUF_NEXTFRAME);
        pt_log("first_flip_ret", r);
    }
    pt_log("render_init_done", 0);
    return 0;
}

/* Диапазоны строк для sim_parallel_range: строки не пересекаются, сетка
 * только читается - гонок нет, panel_rows_touched пишет лишь нижняя половина. */
typedef struct {
    const sim_cell_t *grid;
    int conv_valid;
    int force_panel;
    int zoom, cx, cy; /* вид камеры для convert_rows_zoom */
    const uint8_t *td; /* флаги строк тайлов от симуляции */
    const int16_t *temps; /* плоский temp_grid */
} conv_ctx_t;

/* --- Свечение нагретых материалов (как в эталоне: металлы краснеют с температурой) --- */
static int glow_type(mat_id_t t)
{
    switch (t) {
    case PT_METL: case PT_IRON: case PT_GOLD: case PT_TTAN: case PT_TUNG:
    case PT_PTNM: case PT_BRMT: case PT_BMTL: case PT_WIRE: case PT_SLCN:
    case PT_URAN: case PT_PLUT: case PT_COAL: case PT_BCOL: case PT_GLAS:
    case PT_STNE: case PT_CRMC: case PT_HEAC: case PT_LAMP:
        return 1;
    default:
        return 0;
    }
}
static unsigned char glow_band_of(int tp)
{
    return tp >= 4500 ? (unsigned char)((tp - 4500) / 400 + 1) : 0;
}
static uint32_t glow_blend(uint32_t base, int tp)
{
    static const int16_t stops_t[8] = { 4500, 5500, 6500, 7500, 8500, 10000, 12000, 16000 };
    static const uint8_t stops_c[8][3] = {
        { 70, 0, 0 }, { 150, 12, 0 }, { 225, 35, 0 }, { 255, 85, 0 },
        { 255, 145, 12 }, { 255, 195, 45 }, { 255, 225, 130 }, { 255, 245, 215 }
    };
    int i, f, tr, tg, tb, br, bg, bb;
    if (tp < 4500)
        return base;
    if (tp >= 16000) {
        tr = 255; tg = 245; tb = 215;
    } else {
        for (i = 0; i < 7 && tp >= stops_t[i + 1]; i++)
            ;
        f = (tp - stops_t[i]) * 255 / (stops_t[i + 1] - stops_t[i]);
        tr = stops_c[i][0] + (stops_c[i + 1][0] - stops_c[i][0]) * f / 255;
        tg = stops_c[i][1] + (stops_c[i + 1][1] - stops_c[i][1]) * f / 255;
        tb = stops_c[i][2] + (stops_c[i + 1][2] - stops_c[i][2]) * f / 255;
    }
    f = (tp - 4500) * 255 / 5500; /* доля чёрного тела: к точке плавления METL - полный цвет */
    if (f > 255)
        f = 255;
    br = (int)(base & 0xFFu);
    bg = (int)((base >> 8) & 0xFFu);
    bb = (int)((base >> 16) & 0xFFu);
    br += (tr - br) * f / 255;
    bg += (tg - bg) * f / 255;
    bb += (tb - bb) * f / 255;
    return 0xFF000000u | ((uint32_t)(unsigned char)bb << 16) |
           ((uint32_t)(unsigned char)bg << 8) | (uint32_t)(unsigned char)br;
}


/* Конвертация при зуме/панораме: экранный пиксель (sx,sy) берёт клетку
 * (cx0+sx/zoom, cy0+sy/zoom); diffing идёт по экранным координатам. */
static void convert_rows_zoom(int lo, int hi, void *vctx)
{
    conv_ctx_t *c = (conv_ctx_t *)vctx;
    int sy, sx;
    for (sy = lo; sy < hi; sy++) {
        int cy = c->cy + sy / c->zoom;
        const sim_cell_t *src;
        unsigned char *prev = prev_types + (size_t)sy * SIM_WIDTH;
        unsigned char *pb = prev_band + (size_t)sy * SIM_WIDTH;
        int want;
        uint32_t *row;
        if (cy >= SIM_HEIGHT)
            cy = SIM_HEIGHT - 1;
        want = !c->conv_valid || (c->force_panel && sy >= UI_PANEL_Y) ||
               (c->td && c->td[cy >> SIM_TILE_SHIFT]);
        if (!want) { row_dirty[sy] = 0; continue; }
        src = &c->grid[(size_t)cy * SIM_WIDTH];
        for (sx = 0; sx < SIM_WIDTH; sx++) {
            int cx = c->cx + sx / c->zoom;
            mat_id_t t;
            unsigned char tb;
            if (cx >= SIM_WIDTH)
                cx = SIM_WIDTH - 1;
            t = (mat_id_t)src[cx].type;
            tb = (unsigned int)t < (unsigned int)PT_MAT_COUNT
                   ? (unsigned char)t : 255u;
            prev[sx] = tb;
            if (tb < PT_MAT_COUNT && glow_lut[tb])
                pb[sx] = glow_band_of(c->temps[(size_t)cy * SIM_WIDTH + cx]);
        }
        row_dirty[sy] = 1;
        row_copy[sy] = 2;
        if (sy >= UI_PANEL_Y)
            panel_rows_touched = 1;
        row = ram_fb + (size_t)sy * SIM_WIDTH;
        for (sx = 0; sx < SIM_WIDTH; sx++) {
            int cx = c->cx + sx / c->zoom;
            mat_id_t t;
            uint32_t px;
            if (cx >= SIM_WIDTH)
                cx = SIM_WIDTH - 1;
            t = (mat_id_t)src[cx].type;
            px = (t < PT_MAT_COUNT) ? col32[t] : 0xFF000000u;
            if ((unsigned int)t < (unsigned int)PT_MAT_COUNT && glow_lut[t])
                px = glow_blend(px, c->temps[(size_t)cy * SIM_WIDTH + cx]);
            row[sx] = px;
        }
    }
}


static void convert_rows(int lo, int hi, void *vctx)
{
    conv_ctx_t *c = (conv_ctx_t *)vctx;
    int x, y;
    for (y = lo; y < hi; y++) {
        const sim_cell_t *src = &c->grid[(size_t)y * SIM_WIDTH];
        unsigned char *prev = prev_types + (size_t)y * SIM_WIDTH;
        unsigned char *pb = prev_band + (size_t)y * SIM_WIDTH;
        int want = !c->conv_valid || (c->force_panel && y >= UI_PANEL_Y) ||
                   (c->td && c->td[y >> SIM_TILE_SHIFT]);
        uint32_t *row;
        if (!want) { row_dirty[y] = 0; continue; }
        for (x = 0; x < SIM_WIDTH; x++) {
            mat_id_t t = (mat_id_t)src[x].type;
            unsigned char tb = (unsigned int)t < (unsigned int)PT_MAT_COUNT
                                   ? (unsigned char)t : 255u;
            prev[x] = tb;
            if (tb < PT_MAT_COUNT && glow_lut[tb])
                pb[x] = glow_band_of(c->temps[(size_t)y * SIM_WIDTH + x]);
        }
        row_dirty[y] = 1;
        row_copy[y] = 2; /* нужна в ОБОИХ буферах: этот кадр и следующий */
        if (y >= UI_PANEL_Y)
            panel_rows_touched = 1;
        row = ram_fb + (size_t)y * SIM_WIDTH;
        for (x = 0; x < SIM_WIDTH; x++) {
            mat_id_t t = (mat_id_t)src[x].type;
            uint32_t px = (t < PT_MAT_COUNT) ? col32[t] : 0xFF000000u;
            if ((unsigned int)t < (unsigned int)PT_MAT_COUNT && glow_lut[t])
                px = glow_blend(px, c->temps[(size_t)y * SIM_WIDTH + x]);
            row[x] = px;
        }
    }
}

typedef struct {
    unsigned char *dst;
    unsigned char *srcb;
    size_t row_bytes;
} copy_ctx_t;

static void copy_rows(int lo, int hi, void *vctx)
{
    copy_ctx_t *c = (copy_ctx_t *)vctx;
    int y;
    for (y = lo; y < hi; y++) {
        if (row_dirty[y] || row_copy[y] || y < 56) /* y<56: оверлей+подсказки всегда свежие */
            memcpy(c->dst + (size_t)y * c->row_bytes,
                   c->srcb + (size_t)y * c->row_bytes, c->row_bytes);
        if (row_copy[y])
            row_copy[y]--;
    }
}

void render_frame(void)
{
    const sim_cell_t *grid = sim_grid();
    static int frame_idx;
    static unsigned long long acc_conv, acc_copy;
    static int timed_frames;
    clock_t t0 = clock(), t1, t2;
    int first = (frame_idx == 0);
    uint32_t changes = sim_change_counter();
    if (!glow_lut_ready) {
        int gi;
        for (gi = 0; gi < PT_MAT_COUNT; gi++)
            glow_lut[gi] = (unsigned char)glow_type((mat_id_t)gi);
        glow_lut_ready = 1;
    }
    /* Сканируем только строки тайлов, изменившиеся с прошлого кадра
     * (tile_dirty выставляет симуляция в mark_active/тепле/процессе).
     * Раз в 120 кадров - полный скан страховкой от пропущенных путей. */
    const uint8_t *td = sim_tile_dirty();
    int any_td = 0, ti;
    for (ti = 0; ti < SIM_TILE_ROWS; ti++)
        if (td[ti]) { any_td = 1; break; }
    int scan = !conv_valid || view_force || any_td ||
               (ui_panel_visible != conv_panel_visible) ||
               (frame_idx % 120 == 0);
    (void)changes;
    frame_idx++;
    panel_rows_touched = 0;
    panel_dirty_copy = 0;

    if (scan) {
        conv_ctx_t cctx;
        cctx.grid = grid;
        cctx.conv_valid = conv_valid && !view_force;
        cctx.force_panel = (ui_panel_visible != conv_panel_visible);
        cctx.zoom = view_zoom; cctx.cx = view_cx; cctx.cy = view_cy;
        cctx.td = td; cctx.temps = sim_temp_data();
        if (view_zoom == 1 && view_cx == 0 && view_cy == 0)
            sim_parallel_range(0, SIM_HEIGHT, convert_rows, &cctx);
        else
            sim_parallel_range(0, SIM_HEIGHT, convert_rows_zoom, &cctx);
        view_force = 0;
        conv_panel_visible = ui_panel_visible;
        sim_clear_tile_dirty();
    } else {
        memset(row_dirty, 0, SIM_HEIGHT);
    }
    conv_valid = 1;
    last_change = changes;

    draw_overlay(); /* FPS + имя; внутри - панель (с кэшем) */
    if (panel_dirty_copy) {
        int y;
        for (y = UI_PANEL_Y; y < SIM_HEIGHT; y++)
            row_copy[y] = 2;
    }
    t1 = clock();
    acc_conv += (unsigned long long)(t1 - t0);

    /* В дисплейный буфер - только нужные строки; остальные уже в обоих.
     * Стадии copy/flip таймятся вместе: если ms_copy мал, а FPS в подвале -
     * виновата не отрисовка (см. ms_sim_x1000 в main). */
    {
        copy_ctx_t cctx;
        int y, need = 0;
        cctx.dst = (unsigned char *)fb_base[back_idx];
        cctx.srcb = (unsigned char *)ram_fb;
        cctx.row_bytes = (size_t)SIM_WIDTH * sizeof(uint32_t);
        for (y = 0; y < SIM_HEIGHT; y++)
            if (row_dirty[y] || row_copy[y] || y < 56)
                need++;
        if (need > 400) {
            /* почти весь кадр грязный: одна memcpy дешевле 544 построчных */
            memcpy(cctx.dst, cctx.srcb, (size_t)SIM_WIDTH * SIM_HEIGHT * sizeof(uint32_t));
            for (y = 0; y < SIM_HEIGHT; y++)
                if (row_copy[y])
                    row_copy[y]--;
        } else {
            sim_parallel_range(0, SIM_HEIGHT, copy_rows, &cctx);
        }
    }
    if (first)
        pt_log("f0_before_flip", 0);
    sceDisplayWaitVblankStart();
    {
        int r = sceDisplaySetFrameBuf(&fb[back_idx], SCE_DISPLAY_SETBUF_NEXTFRAME);
        if (first)
            pt_log("f0_flip_ret", r);
    }
    back_idx = 1 - back_idx;
    t2 = clock();
    acc_copy += (unsigned long long)(t2 - t1);
    timed_frames++;
    if (first)
        pt_log("f0_done", 0);
    if (timed_frames >= 600) {
        pt_log("ms_conv_x1000", (long)(acc_conv * 1000000ULL / ((unsigned long long)timed_frames * (unsigned long long)CLOCKS_PER_SEC)));
        pt_log("ms_copy_x1000", (long)(acc_copy * 1000000ULL / ((unsigned long long)timed_frames * (unsigned long long)CLOCKS_PER_SEC)));
        acc_conv = acc_copy = 0;
        timed_frames = 0;
    }
}

void render_shutdown(void)
{
    int i;
    for (i = 0; i < 2; i++)
        if (fb_uid[i] > 0)
            sceKernelFreeMemBlock(fb_uid[i]);
    free(ram_fb);
    free(prev_types);
    free(row_dirty);
    free(row_copy);
    ram_fb = NULL;
    prev_types = NULL;
    row_dirty = NULL;
    row_copy = NULL;
}
