/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef PIPA_LINUX_SUSPEND_H
#define PIPA_LINUX_SUSPEND_H

typedef int suspend_state_t;
#define PM_SUSPEND_ON 0
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3

#define PM_HIBERNATION_PREPARE 0x0001
#define PM_POST_HIBERNATION    0x0002
#define PM_SUSPEND_PREPARE     0x0003
#define PM_POST_SUSPEND        0x0004
#define PM_RESTORE_PREPARE     0x0005
#define PM_POST_RESTORE        0x0006

#ifndef pm_suspend_via_firmware
static inline int pm_suspend_via_firmware(void) { return 0; }
#endif
#ifndef unregister_pm_notifier
#define unregister_pm_notifier(nb) ((void)(nb), 0)
#endif

#endif
