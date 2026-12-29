/* pthread-стабы sceKernel для хост-теста параллельного кода sim.c (-D__vita__). */
#include "psp2/kernel/threadmgr/thread.h"
#include "psp2/kernel/threadmgr/semaphore.h"
#include <pthread.h>
#include <string.h>
typedef struct { pthread_t th; int (*entry)(SceSize, void *); void *argp; } thr_t;
static thr_t thrs[16]; static int nthr;
static void *tramp(void *p) { thr_t *t = (thr_t *)p; t->entry(0, t->argp); return 0; }
int sceKernelCreateThread(const char *name, int (*entry)(SceSize, void *), int prio, SceSize stack, SceUInt attr, int affinity, void *opt)
{
    (void)name; (void)prio; (void)stack; (void)attr; (void)affinity; (void)opt;
    thr_t *t = &thrs[nthr]; memset(t, 0, sizeof(*t)); t->entry = entry; return ++nthr;
}
int sceKernelStartThread(SceUID thid, SceSize arglen, void *argp)
{
    (void)arglen; thr_t *t = &thrs[thid - 1]; t->argp = argp;
    pthread_create(&t->th, NULL, tramp, t); pthread_detach(t->th); return 0;
}
int sceKernelChangeThreadCpuAffinityMask(SceUID thid, int mask) { (void)thid; (void)mask; return 0; }
SceUID sceKernelGetThreadId(void) { return 1; }
typedef struct { pthread_mutex_t m; pthread_cond_t c; int count; int max; } sem_t;
static sem_t sems[16]; static int nsem;
int sceKernelCreateSema(const char *name, unsigned int init, unsigned int max, unsigned int signal, void *opt)
{
    (void)name; (void)signal; (void)opt;
    sem_t *s = &sems[nsem]; pthread_mutex_init(&s->m, NULL); pthread_cond_init(&s->c, NULL);
    s->count = (int)init; s->max = (int)max; nsem++; return nsem;
}
int sceKernelWaitSema(int sema, int signal, void *opt)
{
    (void)opt; sem_t *s = &sems[sema - 1];
    pthread_mutex_lock(&s->m);
    while (s->count < signal) pthread_cond_wait(&s->c, &s->m);
    s->count -= signal; pthread_mutex_unlock(&s->m); return 0;
}
int sceKernelSignalSema(int sema, int signal)
{
    sem_t *s = &sems[sema - 1];
    pthread_mutex_lock(&s->m);
    s->count += signal;
    if (s->max > 0 && s->count > s->max) s->count = s->max;
    pthread_cond_broadcast(&s->c); pthread_mutex_unlock(&s->m); return 0;
}

int sceIoMkdir(const char *dir, unsigned int mode) { (void)dir; (void)mode; return 0; }
