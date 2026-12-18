// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <linux/pm_wakeup.h>
struct wake_lock { struct wakeup_source *ws; };
#define wake_lock_init(l,t,n) ((l)->ws = wakeup_source_register(NULL, n))
#define wake_lock_destroy(l) wakeup_source_unregister((l)->ws)
#define wake_lock(l) __pm_stay_awake((l)->ws)
#define wake_unlock(l) __pm_relax((l)->ws)
#define wake_lock_timeout(l,t) __pm_wakeup_event((l)->ws, jiffies_to_msecs(t))
#define wake_lock_active(l) ((l)->ws->active)
