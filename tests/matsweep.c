/* Аудит всех материалов: капля каждого в запечатанной коробке, 90 кадров.
 * Печатает аномалии по состоянию из таблицы (порошок должен падать, газ - подниматься). */
#include <stdio.h>
#include "sim.h"
#include "materials.h"
static void put(int x, int y, int t) { sim_paint_circle(x, y, 0, (mat_id_t)t); }
static int at(int x, int y) { return sim_grid()[y * SIM_WIDTH + x].type; }
int main(void)
{
    int idx, anomalies = 0;
    for (idx = 1; idx < PT_MAT_COUNT; idx++) {
        int x, y, cnt = 0, cnt0 = 0;
        double cy0 = 0, cy = 0;
        int center_type;
        const mat_props_t *mp = &mat_table[idx];
        sim_init();
        for (x = 465; x <= 495; x++) { put(x, 260, PT_WL_WALL); put(x, 286, PT_WL_WALL); }
        for (y = 260; y <= 286; y++) { put(465, y, PT_WL_WALL); put(495, y, PT_WL_WALL); }
        for (y = 278; y <= 281; y++)
            for (x = 475; x <= 485; x++) { put(x, y, idx); cnt0++; cy0 += y; }
        cy0 /= cnt0;
        { int i; for (i = 0; i < 90; i++) sim_step(); }
        for (y = 261; y <= 285; y++)
            for (x = 466; x <= 494; x++)
                if (at(x, y) == idx) { cnt++; cy += y; }
        if (cnt) cy /= cnt;
        center_type = at(480, 280);
        /* ожидаемое поведение по состоянию; исчезновение = превращение/выгорание - не аномалия само по себе */
        if (cnt > 0) {
            const char *why = NULL;
            if (mp->state == MAT_STATE_POWDER && cy < cy0 + 1.5) why = "powder did not fall";
            else if (mp->state == MAT_STATE_LIQUID && cy < cy0 - 0.5) why = "liquid floated up";
            else if (mp->state == MAT_STATE_GAS && cy > cy0 - 1.5) why = "gas did not rise";
            if (why) {
                anomalies++;
                printf("ANOMALY idx=%d %-10s state=%d rem=%d/%d cy %.1f->%.1f (%s) center=%s\n",
                       idx, mp->name, (int)mp->state, cnt, cnt0, cy0, cy, why,
                       center_type < PT_MAT_COUNT ? mat_table[center_type].name : "?");
            }
        }
    }
    printf("sweep done, anomalies=%d of %d materials\n", anomalies, PT_MAT_COUNT - 1);
    return 0;
}
