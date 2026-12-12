/* SPDX-License-Identifier: GPL-2.0 */
/*
 * onyx (MT8168): kernel APIs the MediaTek connectivity drivers (written for
 * 4.14-5.15) use under names 6.18 has changed. Included before every file
 * (-include), so only renames belong here; changed semantics are fixed in
 * the sources.
 */
#ifndef ONYX_618_COMPAT_H
#define ONYX_618_COMPAT_H
#include <linux/version.h>
#include <linux/timer.h>
#include <linux/io.h>
#include <linux/dma-mapping.h>
#include <linux/sched/clock.h>
/* Moved out of linux/netdevice.h (GRO 6.x, RPS 6.10, rx queues 6.6). */
#include <linux/netdevice.h>
#include <net/gro.h>
#include <net/rps.h>
#include <net/netdev_rx_queue.h>
#include "onyx_conn_config.h"

#ifndef from_timer
#define from_timer(var, callback_timer, timer_fieldname) \
	timer_container_of(var, callback_timer, timer_fieldname)
#endif
#define del_timer(t) timer_delete(t)
#define del_timer_sync(t) timer_delete_sync(t)
#define ioremap_nocache(addr, size) ioremap(addr, size)
#define netif_rx_ni(skb) netif_rx(skb) /* any context since 5.18 */
#define dma_zalloc_coherent(dev, size, handle, gfp) \
	dma_alloc_coherent(dev, size, handle, gfp) /* zeroed since 5.0 */

/*
 * struct timeval/timespec and the calls returning them were removed (y2038).
 * The drivers use them for log time stamps and intervals: the 64-bit types
 * have the same field names. The kernel headers are included above, so the
 * names are replaced only in the drivers.
 */
#include <linux/ktime.h>
#include <linux/time64.h>
#include <linux/timekeeping.h>
#define timeval __kernel_old_timeval
#define timespec timespec64
#define ktime_to_timespec(kt) ktime_to_timespec64(kt)
#define getnstimeofday(ts) ktime_get_real_ts64(ts)
#define get_monotonic_boottime(ts) ktime_get_boottime_ts64(ts)
static inline void do_gettimeofday(struct __kernel_old_timeval *tv)
{
	struct timespec64 now;

	ktime_get_real_ts64(&now);
	tv->tv_sec = now.tv_sec;
	tv->tv_usec = now.tv_nsec / NSEC_PER_USEC;
}

#endif
