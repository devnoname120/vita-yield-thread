#ifndef VITA_YIELD_RELAY_H
#define VITA_YIELD_RELAY_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VitaYieldRelay VitaYieldRelay;

typedef enum VitaYieldDisposition {
    VYR_NOT_STARTED = 0,
    VYR_COMPLETED = 1,
    VYR_INDETERMINATE = 2
} VitaYieldDisposition;

enum {
    VYR_OK = 0,
    VYR_ARGUMENT = -28673,
    VYR_OWNER = -28674,
    VYR_CONFIGURATION = -28675,
    VYR_CLOSED = -28676,
    VYR_MEMORY = -28677,
    VYR_PROTOCOL = -28678,
    VYR_THREAD_STORAGE = -28679
};

/* Fixed priority and explicit one-core affinity must remain stable until destroy. */
int vitaYieldRelayCreate(VitaYieldRelay **relay);
int vitaYieldRelayYield(VitaYieldRelay *relay);
int vitaYieldRelayYieldEx(VitaYieldRelay *relay, VitaYieldDisposition *disposition);
/* On cleanup failure the pointer remains valid for another owner-side destroy. */
int vitaYieldRelayDestroy(VitaYieldRelay **relay);

#ifdef __cplusplus
}
#endif
#endif
