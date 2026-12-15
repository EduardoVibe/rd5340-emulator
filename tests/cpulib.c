/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "../src/arm7.h"
#include <string.h>
static u8 code[4096], ram[65536];
static arm7 C;
static int mis, oob;
#define RB 0x14000000u
static u8 *p(u32 a) {
    if (a - 0x1000u < 4096)
        return code + (a - 0x1000);
    if (a - RB < 65536)
        return ram + (a - RB);
    oob = 1;
    static u8 z[8];
    return z;
}
u32 bus_fetch32(void *x, u32 a) {
    (void)x;
    u32 v;
    memcpy(&v, p(a), 4);
    return v;
}
u32 bus_fetch16(void *x, u32 a) {
    (void)x;
    u16 v;
    memcpy(&v, p(a), 2);
    return v;
}
u32 bus_r32(void *x, u32 a) { return bus_fetch32(x, a); }
u32 bus_r16(void *x, u32 a) { return bus_fetch16(x, a); }
u32 bus_r8(void *x, u32 a) {
    (void)x;
    return *p(a);
}
void bus_w32(void *x, u32 a, u32 v) {
    (void)x;
    memcpy(p(a), &v, 4);
}
void bus_w16(void *x, u32 a, u32 v) {
    (void)x;
    memcpy(p(a), &v, 2);
}
void bus_w8(void *x, u32 a, u32 v) {
    (void)x;
    *p(a) = (u8)v;
}
u8 *t_code(void) { return code; }
u8 *t_ram(void) { return ram; }
int t_run(u32 *regs, u32 *cpsr) {
    oob = mis = 0;
    arm7_reset(&C);
    arm7_set_cpsr(&C, *cpsr);
    memcpy(C.r, regs, 64);
    arm7_step(&C);
    memcpy(regs, C.r, 64);
    *cpsr = C.cpsr;
    return oob;
}
