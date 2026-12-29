#include "materials.h"
#include "sim.h"
#include "render.h"

/*
 * Только подтверждённые VitaSDK-вызовы (vita-headers, include/psp2/):
 *   sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG)
 *   sceCtrlPeekBufferPositive(0, &pad, 1)      - порт по документации: use 0
 *   sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START)
 *   sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1)
 *   кнопки SCE_CTRL_UP/DOWN/LEFT/RIGHT/L1/R1/START/SELECT/TRIANGLE/CIRCLE/SQUARE
 * Координаты переднего тачскрина 1920x1088 -> экран 960x544 делением на 2
 * (так в vitasdk-samples/xerpi vitahelloworld: 1920 touch => 960 display).
 * Всё остальное, чего здесь нет, в API не выдумывается.
 */
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/power.h>
#include <stdio.h>
#include <time.h>

/*
 * Раскладка кнопок. В ТЗ были "левый/правый тачскрин", на Vita их нет -
 * пользователь выбрал "только передний экран", поэтому:
 *   передний тачскрин          - рисовать выбранным материалом
 *   SQUARE (удерживать) + тач  - ластик PT_NONE
 *   D-Pad LEFT/RIGHT           - предыдущая/следующая категория
 *   D-Pad UP/DOWN              - та же смена категории (не было уточнено)
 *   L1/R1                      - предыдущий/следующий материал в категории
 *   SELECT                     - скрыть/показать нижнее меню (как в TPT:
 *                                вкладки категорий и сетка элементов внизу
 *                                экрана, выбор тапом; рисование - выше меню)
 *   START                      - пауза
 *   TRIANGLE                   - следующий размер кисти
 *   CIRCLE                     - очистить всё
 */
static const int brush_radii[] = { 0, 1, 2, 4, 8, 16 };

/* Диагностика запуска: каждая строка сразу пишется на ux0: и флешится,
 * чтобы последняя строка лога показывала, где именно умерло приложение. */
static FILE *pt_logf;
void pt_log(const char *tag, long val)
{
    if (!pt_logf)
        return;
    fprintf(pt_logf, "%s %ld\n", tag, val);
    fflush(pt_logf);
}
#define BRUSH_COUNT ((int)(sizeof(brush_radii) / sizeof(brush_radii[0])))

static int selected_mat;
static int selected_cat;
static int sim_speed = 1;    /* шагов симуляции за кадр (настройка) */
static int fps_overlay_on = 1;
static int slot_mask;        /* какие слоты сохранений не пусты */
static int brush_idx = 2; /* радиус 2 */
static int brush_shape; /* 0 круг, 1 квадрат, 2 линия */
static const int zoom_levels[4] = { 1, 2, 3, 4 };
static int zoom_idx;      /* индекс в zoom_levels */
static int view_cx, view_cy; /* левый-верхний угол видимого окна в клетках */
static int last_touch_cx = -1, last_touch_cy = -1; /* предыдущая клетка касания (для линии) */

static void view_clamp(void)
{
    int z = zoom_levels[zoom_idx];
    int vw = (SIM_WIDTH + z - 1) / z, vh = (SIM_HEIGHT + z - 1) / z;
    if (view_cx < 0) view_cx = 0;
    if (view_cy < 0) view_cy = 0;
    if (view_cx > SIM_WIDTH - vw) view_cx = SIM_WIDTH - vw;
    if (view_cy > SIM_HEIGHT - vh) view_cy = SIM_HEIGHT - vh;
}

static void zoom_step(int dir)
{
    int ni = zoom_idx + dir, oz, nz, ccx, ccy;
    if (ni < 0 || ni >= 4)
        return;
    oz = zoom_levels[zoom_idx]; nz = zoom_levels[ni];
    ccx = view_cx + (SIM_WIDTH / 2) / oz;
    ccy = view_cy + (SIM_HEIGHT / 2) / oz;
    zoom_idx = ni;
    view_cx = ccx - (SIM_WIDTH / 2) / nz;
    view_cy = ccy - (SIM_HEIGHT / 2) / nz;
    view_clamp();
}
static int paused;
static int menu_mode;

static int first_in_category(int cat)
{
    int i;
    for (i = 0; i < PT_MAT_COUNT; i++)
        if (mat_table[i].category == cat)
            return i;
    return PT_NONE;
}

static void change_category(int dir)
{
    selected_cat = (selected_cat + dir + CAT_COUNT + 3) % (CAT_COUNT + 3);
    if (selected_cat < CAT_COUNT)
        selected_mat = first_in_category(selected_cat);
}

/* Действия страниц SAVES/SETUP (out_mat из ui_hit) */
static void panel_action(int cat, int act)
{
    if (cat == CAT_COUNT) { /* сохранения */
        int slot = act & 15;
        if (act & 16) {
            if (sim_slot_delete(slot))
                slot_mask &= ~(1 << slot);
        } else if (sim_slot_exists(slot)) {
            sim_snapshot(); /* загрузка отменяема */
            pt_log("load_slot", slot * 10 + (sim_load_slot(slot) ? 1 : 0));
        } else {
            int ok = sim_save_slot(slot);
            pt_log("save_slot", slot * 10 + (ok ? 1 : 0));
            if (ok)
                slot_mask |= (1 << slot);
        }
    } else if (cat == CAT_COUNT + 2) { /* пресеты v26: 50..53 */
        int id = act - 50;
        if (id >= 0 && id < SIM_PRESET_COUNT) {
            sim_snapshot(); /* загрузка пресета отменяема */
            sim_preset(id);
            pt_log("preset", id);
            pt_log("preset_ok", (long)id * 10 + 1);
        }
    } else if (cat == CAT_COUNT + 1) { /* настройки */
        switch (act) {
        case 40: brush_idx = (brush_idx + 1) % BRUSH_COUNT; break;
        case 41: sim_speed = sim_speed % 3 + 1; break;
        case 42: fps_overlay_on = !fps_overlay_on; break;
        case 43: sim_undo(); break;
        case 44: sim_snapshot(); sim_clear(); break;
        case 45: brush_shape = (brush_shape + 1) % 3; break;
        }
    }
}

static void cycle_material(int dir)
{
    int step;
    if (selected_cat >= CAT_COUNT)
        return; /* на страницах SAVES/SETUP материалы не листаем */
    for (step = 0; step < PT_MAT_COUNT; step++) {
        selected_mat = (selected_mat + dir + PT_MAT_COUNT) % PT_MAT_COUNT;
        if (mat_table[selected_mat].category == selected_cat)
            return;
    }
}

int main(void)
{
    unsigned int prev_buttons = 0;
    long frame_no = 0;
    clock_t fps_start = 0;
    clock_t fps_last = 0;
    int touch_active_prev = 0;
    unsigned long long sim_acc = 0;
    unsigned long sim_frames = 0;
    float fps_ema = 0.0f;

    pt_logf = fopen("ux0:data/ptvita.log", "w");
    pt_log("start", 0);

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

    {
        FILE *t = fopen("ur0:data/libshacccg.suprx", "rb");
        pt_log("shacc_ur0", t ? 1 : 0);
        if (t) fclose(t);
        t = fopen("ux0:data/libshacccg.suprx", "rb");
        pt_log("shacc_ux0", t ? 1 : 0);
        if (t) fclose(t);
    }

    pt_log("pwr_arm", scePowerSetArmClockFrequency(444));
    pt_log("pwr_bus", scePowerSetBusClockFrequency(222));
    pt_log("pwr_gpu", scePowerSetGpuClockFrequency(222));

    pt_log("before_sim_init", 0);
    sim_init();
    pt_log("after_sim_init", 0);
    pt_log("data_dir", sim_ensure_data_dir());
    pt_log("before_render_init", 0);
    {
        int r = render_init();
        pt_log("render_init_ret", r);
        if (r < 0)
            return 1;
    }
    pt_log("after_render_init", 0);

    selected_mat = PT_SAND;
    selected_cat = mat_table[PT_SAND].category;
    { int i; for (i = 0; i < 4; i++) if (sim_slot_exists(i)) slot_mask |= (1 << i); }

    for (;;) {
        SceCtrlData pad;
        SceTouchData touch;
        unsigned int pressed;

        sceCtrlPeekBufferPositive(0, &pad, 1);
        pressed = pad.buttons & ~prev_buttons;
        prev_buttons = pad.buttons;

        if (pressed & SCE_CTRL_START)
            paused = !paused;
        if (pressed & SCE_CTRL_SELECT)
            menu_mode = !menu_mode;
        if (pressed & SCE_CTRL_CIRCLE) {
            sim_snapshot(); /* снимок перед очисткой - можно отменить */
            sim_clear();
        }
        if ((pressed & SCE_CTRL_CROSS) && (pad.buttons & SCE_CTRL_L1))
            sim_undo(); /* L1+X: отмена последнего штриха */
        else if ((pressed & SCE_CTRL_CROSS) && paused)
            sim_step(); /* пауза + X: один шаг симуляции */
        else if (pressed & SCE_CTRL_CROSS) {
            sim_undo(); /* просто X: ещё одна отмена (undo в v19 не срабатывал у пользователя) */
            pt_log("undo_depth", sim_undo_count());
        }
        if ((pressed & SCE_CTRL_TRIANGLE) && !(pad.buttons & SCE_CTRL_L1))
            brush_idx = (brush_idx + 1) % BRUSH_COUNT;
        if (pressed & SCE_CTRL_RIGHT)
            change_category(1);
        if (pressed & SCE_CTRL_LEFT)
            change_category(-1);
        if (pressed & SCE_CTRL_DOWN)
            change_category(1);
        if (pressed & SCE_CTRL_UP)
            change_category(-1);
        if ((pressed & SCE_CTRL_L1) && (pad.buttons & SCE_CTRL_TRIANGLE))
            cycle_material(-1); /* TRIANGLE+L1: предыдущий элемент */
        else if (pressed & SCE_CTRL_L1)
            zoom_step(1);     /* L1 - приблизить */
        if (pressed & SCE_CTRL_L2)
            zoom_step(-1);    /* L2 - отдалить */
        if (pressed & SCE_CTRL_R2)
            brush_shape = (brush_shape + 1) % 3; /* R2 - форма кисти */
        if (pressed & SCE_CTRL_R1)
            cycle_material(1);

        sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
        {
            int touch_active = touch.reportNum > 0;
            if (touch_active) { /* рисовать можно и на паузе, шаг - кнопкой X */
                int tx = (int)touch.report[0].x / 2;
                int ty = (int)touch.report[0].y / 2;
                if (tx < 0) tx = 0;
                if (tx >= SIM_WIDTH) tx = SIM_WIDTH - 1;
                if (ty < 0) ty = 0;
                if (ty >= SIM_HEIGHT) ty = SIM_HEIGHT - 1;
                int ccx, ccy;
                { int z = zoom_levels[zoom_idx];
                  ccx = view_cx + tx / z;
                  ccy = view_cy + ty / z;
                  if (ccx >= SIM_WIDTH) ccx = SIM_WIDTH - 1;
                  if (ccy >= SIM_HEIGHT) ccy = SIM_HEIGHT - 1;
                }
                if (!menu_mode && ty >= UI_PANEL_Y) {
                    /* нижнее меню: выбор по начальному касанию */
                    if (!touch_active_prev) {
                        int nc, nm;
                        if (ui_hit(tx, ty, selected_cat, selected_mat, &nc, &nm)) {
                            if (nc >= CAT_COUNT && nm < 0)
                                selected_cat = nc; /* вкладка SAVES/SETUP */
                            else if (nc >= CAT_COUNT)
                                panel_action(nc, nm);
                            else {
                                selected_cat = nc;
                                selected_mat = nm;
                            }
                        }
                    }
                } else if (pad.buttons & SCE_CTRL_R1) {
                    /* пипетка: удерживаем R1 и касаемся клетки */
                    mat_id_t picked = (mat_id_t)sim_grid()[ccy * SIM_WIDTH + ccx].type;
                    if (picked != PT_NONE) {
                        selected_mat = picked;
                        selected_cat = mat_table[picked].category;
                    }
                } else {
                    mat_id_t paint_mat = (pad.buttons & SCE_CTRL_SQUARE)
                        ? PT_NONE : (mat_id_t)selected_mat;
                    if (!touch_active_prev)
                        sim_snapshot(); /* новый штрих - снимок для отмены */
                    if (brush_shape == 1)
                        sim_paint_square(ccx, ccy, brush_radii[brush_idx], paint_mat);
                    else if (brush_shape == 2) {
                        if (last_touch_cx >= 0)
                            sim_paint_line(last_touch_cx, last_touch_cy, ccx, ccy, brush_radii[brush_idx], paint_mat);
                        else
                            sim_paint_circle(ccx, ccy, brush_radii[brush_idx], paint_mat);
                    } else
                        sim_paint_circle(ccx, ccy, brush_radii[brush_idx], paint_mat);
                    last_touch_cx = ccx; last_touch_cy = ccy;
                }
            }
            if (!touch_active) { last_touch_cx = -1; last_touch_cy = -1; }
            touch_active_prev = touch_active;
        }

        if (!paused) {
            clock_t sim_t0 = clock();
            int sp;
            for (sp = 0; sp < sim_speed; sp++)
                sim_step();
            sim_acc += (unsigned long long)(clock() - sim_t0);
            sim_frames++;
        }
        { int z = zoom_levels[zoom_idx];
          if (z > 1) {
              int rx = (int)pad.rx - 128, ry = (int)pad.ry - 128;
              if (rx > 24 || rx < -24) view_cx += rx / 14;
              if (ry > 24 || ry < -24) view_cy += ry / 14;
              view_clamp();
          }
          render_set_view(z, view_cx, view_cy);
        }
        render_frame();
        {
            clock_t now = clock();
            if (fps_last) {
                double dt = (double)(now - fps_last) / (double)CLOCKS_PER_SEC;
                if (dt > 0.0) {
                    float f = (float)(1.0 / dt);
                    fps_ema = fps_ema > 0.0f ? fps_ema * 0.9f + f * 0.1f : f;
                }
            }
            fps_last = now;
        }
        {
            char ov_name[40];
            snprintf(ov_name, sizeof(ov_name), "%s%s", mat_table[selected_mat].name,
                     paused ? " [||]" : "");
            render_set_overlay((int)(fps_ema + 0.5f), ov_name);
            render_set_overlay_enabled(fps_overlay_on);
        }
        {
            /* Подсказки новичку: ротация сменяемых советов первые 3 минуты,
             * на паузе - контекстная. Шрифт сцены - только ASCII. */
            static const char *tips[][2] = {
                { "TOUCH SCREEN TO PAINT", "SELECT - MATERIAL PANEL" },
                { "L1/L2 - ZOOM, RIGHT STICK - PAN", "R2 - BRUSH SHAPE" },
                { "TRIANGLE - BRUSH SIZE", "TRIANGLE+L1 - PREV ELEM" },
                { "R1 AND TOUCH - EYEDROPPER", "CROSS - UNDO LAST STROKE" },
                { "CIRCLE - CLEAR ALL", "SAVES AND SETUP - BOTTOM TABS" },
                { "SPARK RUNS THROUGH METAL", "METAL CARRIES HEAT FAR" },
                { "PRESETS TAB - READY SCENES", "HOUSE, FLAT, ATOMIC, STEAM" },
                { "FIRE HEATS COAL UNTIL IT BURNS", "SPARK IGNITES DIESEL VAPOR" },
            };
            const char *h1 = "", *h2 = "";
            if (paused) {
                h1 = "PAUSED: CROSS - ONE STEP";
                h2 = "YOU CAN PAINT WHILE PAUSED";
            } else if (frame_no < 60L * 180L) {
                int ti = (int)(frame_no / 360) % 8;
                h1 = tips[ti][0];
                h2 = tips[ti][1];
            }
            render_set_hints(h1, h2);
        }
        render_set_panel_data(slot_mask, brush_idx, sim_speed, fps_overlay_on, brush_shape);
        render_set_ui(selected_cat, selected_mat, !menu_mode);
        frame_no++;
        if (frame_no == 1) {
            pt_log("first_frame_done", 0);
            fps_start = clock();
        } else if (frame_no % 600 == 0) {
            clock_t clk_now = clock();
            pt_log("frames", frame_no);
            pt_log("clk_start", (long)fps_start);
            pt_log("clk_now", (long)clk_now);
            pt_log("fps1000", (fps_start && clk_now > fps_start)
                       ? (long)((frame_no - 1) * (long long)CLOCKS_PER_SEC * 1000LL / (long long)(clk_now - fps_start))
                       : -1);
            pt_log("ms_sim_x1000", sim_frames ? (long)(sim_acc * 1000000ULL / ((unsigned long long)sim_frames * (unsigned long long)CLOCKS_PER_SEC)) : -1);
            sim_acc = 0;
            sim_frames = 0;
        }
    }

    return 0; /* недостижимо: выход - кнопкой HOME на самой Vita */
}
