/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_MATISSE_EARLYLOG_H
#define _LINUX_MATISSE_EARLYLOG_H

#include <linux/stdarg.h>
#include <linux/types.h>

#ifdef CONFIG_MATISSE_EARLYLOG
void matisse_earlylog_init(void);
void matisse_earlylog_stage(u32 stage);
void matisse_earlylog_printk(const char *fmt, va_list args);
void matisse_earlylog_put(const char *fmt, ...) __printf(1, 2);
#else
static inline void matisse_earlylog_init(void) { }
static inline void matisse_earlylog_stage(u32 stage) { }
static inline void matisse_earlylog_printk(const char *fmt, va_list args) { }
static inline void matisse_earlylog_put(const char *fmt, ...) { }
#endif

#endif /* _LINUX_MATISSE_EARLYLOG_H */
