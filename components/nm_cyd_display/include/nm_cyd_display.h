#pragma once

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(CONFIG_NM_CYD_C5_DISPLAY)

/** Initialize the NM-CYD-C5 status display task. */
void nm_cyd_display_init(void);

#else

static inline void nm_cyd_display_init(void) {}

#endif

#ifdef __cplusplus
}
#endif
