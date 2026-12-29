#ifndef STUB_SEMA_H
#define STUB_SEMA_H
int sceKernelCreateSema(const char *name, unsigned int init, unsigned int max, unsigned int signal, void *opt);
int sceKernelWaitSema(int sema, int signal, void *opt);
int sceKernelSignalSema(int sema, int signal);
#endif
