#ifndef RENDER_H
#define RENDER_H

#define UI_PANEL_Y 448 /* верхняя граница нижнего меню (категории+элементы) */

/* Отрисовка сетки sim.c: сборка кадра в RAM-буфере, memcpy в один из
 * двух CDRAM-фреймбуферов SceDisplay (960x544, A8B8G8R8), без vitaGL. */
/* Диагностический лог в ux0:data/ptvita.log (только для отладки запуска). */
void pt_log(const char *tag, long val);
void render_set_overlay(int fps, const char *mat_name); /* FPS + имя выбранного материала для оверлея */
void render_set_overlay_enabled(int on); /* 0 - не рисовать FPS/имя (настройка) */
void render_set_panel_data(int saves_mask, int brush_idx, int sim_speed, int fps_on, int brush_shape); /* страница SAVES/SETUP в панели */
void render_set_view(int zoom, int cx, int cy); /* камера: зум 1..4 и левый-верхний клеточный угол видимого окна */
void render_set_hints(const char *h1, const char *h2); /* подсказки новичку (2 строки под оверлеем) */
void render_set_ui(int category, int material, int panel_visible);
/* Хит-тест нижнего меню по экранным координатам; 1 = попали по кнопке. */
int ui_hit(int sx, int sy, int cur_cat, int cur_mat, int *out_cat, int *out_mat);
int  render_init(void);     /* 0 - OK, <0 - ошибка (malloc/аллокация CDRAM) */
void render_frame(void);    /* собрать картинку и показать (флип фреймбуфера) */
void render_shutdown(void); /* освободить фреймбуферы и RAM-буфер */

#endif /* RENDER_H */
