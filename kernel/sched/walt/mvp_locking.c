// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-2025, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <trace/hooks/dtask.h>
#include "kernel/locking/mutex.h"
#include "walt.h"

static void android_vh_alter_mutex_list_add(void *unused, struct mutex *lock,
				struct mutex_waiter *waiter, struct list_head *list,
				bool *already_on_list)
{
	struct walt_task_struct *wts_waiter =
		(struct walt_task_struct *)android_task_vendor_data(current);
	struct mutex_waiter *first, *pos;
	struct walt_task_struct *wts;

	if (unlikely(walt_disabled))
		return;

	if (!lock || !waiter || !list)
		return;

	if (!is_mvp(wts_waiter))
		return;

	/* Linux 7.4 uses a headless circular list rooted at lock->first_waiter. */
	first = lock->first_waiter;
	if (!first)
		return;

	pos = first;
	do {
		wts = (struct walt_task_struct *)
			android_task_vendor_data((struct task_struct *)(pos->task));
		if (!is_mvp(wts)) {
			list_add_tail(&waiter->list, &pos->list);
			if (pos == first)
				lock->first_waiter = waiter;
			*already_on_list = true;
			break;
		}
		pos = list_next_entry(pos, list);
	} while (pos != first);
}

void walt_mvp_lock_ordering_init(void)
{
	register_trace_android_vh_alter_mutex_list_add(android_vh_alter_mutex_list_add, NULL);
}
