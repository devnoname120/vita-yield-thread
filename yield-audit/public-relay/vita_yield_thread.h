#ifndef VITA_YIELD_THREAD_H
#define VITA_YIELD_THREAD_H

#include "vita_yield_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

int vitaYieldThread(void);
int vitaYieldThreadEx(VitaYieldDisposition *disposition);
int vitaYieldThreadCleanup(void);
int vitaYieldThreadHasRelay(void);
unsigned vitaYieldThreadLiveCount(void);

#ifdef __cplusplus
}
#endif
#endif
