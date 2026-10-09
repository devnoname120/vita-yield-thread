#ifndef RELAY_TEST_API_H
#define RELAY_TEST_API_H
#include <stddef.h>
#include <stdint.h>
typedef int SceUID;
typedef size_t SceSize;
typedef unsigned SceUInt;
#define SCE_KERNEL_CPU_MASK_USER_0 0x00010000
#define SCE_KERNEL_CPU_MASK_USER_1 0x00020000
#define SCE_KERNEL_CPU_MASK_USER_2 0x00040000
typedef int (*SceKernelThreadEntry)(SceSize, void *);
typedef int (*TestOwnerLockHook)(void *);
typedef struct { SceSize size; SceUID currentOwnerId; } SceKernelMutexInfo;
SceUID sceKernelGetThreadId(void);
void *sceKernelGetTLSAddr(int key);
int sceKernelGetThreadCurrentPriority(void);
int sceKernelGetThreadCpuAffinityMask(SceUID);
SceUID sceKernelCreateMutex(const char *, SceUInt, int, void *);
int sceKernelDeleteMutex(SceUID);
int sceKernelLockMutex(SceUID, int, unsigned *);
int sceKernelUnlockMutex(SceUID, int);
int sceKernelGetMutexInfo(SceUID, SceKernelMutexInfo *);
SceUID sceKernelCreateCond(const char *, SceUInt, SceUID, const void *);
int sceKernelDeleteCond(SceUID);
int sceKernelWaitCond(SceUID, unsigned *);
int sceKernelSignalCond(SceUID);
SceUID sceKernelCreateThread(const char *, SceKernelThreadEntry, int, SceSize, SceUInt, int, const void *);
int sceKernelStartThread(SceUID, SceSize, void *);
int sceKernelWaitThreadEnd(SceUID, int *, unsigned *);
int sceKernelDeleteThread(SceUID);
void test_set_priority(int);
void test_set_affinity(int);
void test_fail_creation(int);
void test_fail_deletion(int);
void test_set_identity(int);
unsigned test_live_objects(void);
unsigned test_owner_waits(void);
void test_spurious_once(void);
void test_fail_owner_wait(int);
void test_fail_helper_wait(int);
void test_fail_before_owner_lock(int);
enum TestOperation {
    TEST_LOCK, TEST_UNLOCK, TEST_SIGNAL, TEST_JOIN, TEST_INFO,
    TEST_PRIORITY, TEST_AFFINITY, TEST_ID, TEST_TLS, TEST_OPERATION_COUNT
};
void test_fail_operation(enum TestOperation, int helper, int target);
int test_failure_consumed(enum TestOperation, int helper);
int test_operation_count(enum TestOperation, int helper);
unsigned test_tls_addr_calls(void);
void test_set_tls_token(uintptr_t token);
void test_clear_operation_failures(void);
void test_set_owner_lock_hook(TestOwnerLockHook, void *);
int test_owner_lock_hook_result(void);
#endif
