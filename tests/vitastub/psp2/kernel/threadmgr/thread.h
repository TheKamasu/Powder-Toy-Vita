#ifndef STUB_THREAD_H
#define STUB_THREAD_H
typedef int SceUID;
typedef unsigned int SceSize;
typedef unsigned int SceUInt;
#define SCE_KERNEL_CPU_MASK_USER_0  0x00010000
#define SCE_KERNEL_CPU_MASK_USER_1  0x00020000
#define SCE_KERNEL_CPU_MASK_USER_2  0x00040000
#define SCE_KERNEL_CPU_MASK_SYSTEM  0x00080000
int sceKernelCreateThread(const char *name, int (*entry)(SceSize, void *), int prio, SceSize stack, SceUInt attr, int affinity, void *opt);
int sceKernelStartThread(SceUID thid, SceSize arglen, void *argp);
int sceKernelChangeThreadCpuAffinityMask(SceUID thid, int mask);
SceUID sceKernelGetThreadId(void);
#endif
