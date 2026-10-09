#ifndef VYR_HOST_THREADMGR_THREAD_H
#define VYR_HOST_THREADMGR_THREAD_H

int sceKernelDelayThread(unsigned usec);
int sceKernelExitDeleteThread(int status);
int sceKernelExitThread(int status);

#endif
