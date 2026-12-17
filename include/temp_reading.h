/* SPDX-License-Identifier: GPL-2.0 */
/*
 * temp_reading.h —— 内核态/用户态共享的温度读数结构体
 *
 * 这是驱动与用户态程序之间的 ABI 契约：
 *   - 内核侧 include 此头，read() 返回一个完整结构体
 *   - 用户侧 include 此头，解析 read() 返回的数据
 *
 * 为什么带时间戳：采样在内核触发（timer），时间戳在 work 回调里打点
 * 最准（ktime_get_boottime），用户态上报 TLV 时无需再补时间。
 *
 * 使用 __s64/__s32（而非 s64/s32）：用户态程序 include 此头时可能
 * 没有 s64 类型定义，__s64 来自 <linux/types.h>（内核）或需用户态自己
 * typedef。用户态简单做法：include <stdint.h> 然后用 int64_t 对应。
 */

#ifndef _TEMP_READING_H
#define _TEMP_READING_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

struct temp_reading {
#ifdef __KERNEL__
	__s64 ts_us;      /* 采样时刻（微秒，CLOCK_MONOTONIC） */
	__s32 milli_c;    /* 温度（毫摄氏度） */
#else
	int64_t ts_us;
	int32_t milli_c;
#endif
};

#endif /* _TEMP_READING_H */