/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* ARM7TDMI (ARMv4T) interpreter */
#ifndef ARM7_H
#define ARM7_H
#include <stdint.h>
#include <stdbool.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;

enum { M_USR = 0x10, M_FIQ = 0x11, M_IRQ = 0x12, M_SVC = 0x13, M_ABT = 0x17, M_UND = 0x1b, M_SYS = 0x1f };
#define F_N 0x80000000u
#define F_Z 0x40000000u
#define F_C 0x20000000u
#define F_V 0x10000000u
#define F_I 0x80u
#define F_F 0x40u
#define F_T 0x20u

typedef struct arm7 {
    u32 r[16]; /* r[15] = address of the next instruction to execute */
    u32 cpsr;
    u32 spsr[6]; /* usr(unused) fiq irq svc abt und */
    u32 b13[6], b14[6];
    u32 fiq8[5], usr8[5]; /* banked r8-r12 */
    bool irq_line, fiq_line;
    u64 cycles, insns;
    u32 cur;        /* address of the current instruction */
    bool abort_req; /* the bus requested a data abort */
    void *ctx;
} arm7;

/* bus, provided by the board */
u32 bus_fetch32(void *ctx, u32 a);
u32 bus_fetch16(void *ctx, u32 a);
u32 bus_r32(void *ctx, u32 a);
u32 bus_r16(void *ctx, u32 a);
u32 bus_r8(void *ctx, u32 a);
void bus_w32(void *ctx, u32 a, u32 v);
void bus_w16(void *ctx, u32 a, u32 v);
void bus_w8(void *ctx, u32 a, u32 v);

void arm7_reset(arm7 *c);
void arm7_step(arm7 *c);
void arm7_set_cpsr(arm7 *c, u32 v);
void arm7_exception(arm7 *c, u32 vec, u32 mode, u32 lr, bool fiqmask);
#endif
