/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* LG RD5340 board: MSM6025 + NOR flash + RAM + PMIC over SBI */
#ifndef MSM_H
#define MSM_H
#include "arm7.h"
#define FLASH_SIZE 0x02000000u /* ROM_CS window: 32 MB; the known image covers 4 MB */
#define RAM_BASE 0x14000000u
#define RAM_SIZE 0x00400000u
#define CPU_HZ 27000000u                             /* APPROXIMATION: the real MCLK is not known */
#define TICK_CYC (u32)((u64)CPU_HZ * 5125 / 1000000) /* 39x5+10 ms every 40 ticks = 5.125 ms */

typedef struct {
    u32 pc, a, last;
    u8 sz, wr;
    u64 n, first;
} tr_ent;
typedef struct msm {
    arm7 cpu;
    u8 *flash, *ram;
    u32 flash_img; /* bytes loaded from the image */
    int fstate;
    u32 flash_writes;
    u8 hw3[0x10000], hw8[0x1000], hw9[0x1000], hwA[0x1000];
    u32 int0, int1, en0, en1; /* interrupt controller */
    u32 gst[4], gen[4], gpol[4], gdet[4], gin[4], gout[4], goe[4];
    u64 next_tick;
    u8 sbi[64][128];
    u32 sbi_id;
    u32 sbi_cmd[3], sbi_rsp[3];
    int sbi_n;
    u8 uart_tx[3][65536];
    u32 uart_n[3];
    struct {
        u16 fb[132 * 132];
        u8 cmd, n, p[8];
        u8 x0, x1, y0, y1, x, y;
        bool on, vert;
        u32 writes, frames;
    } lcd;
    u8 keys[4]; /* keys[row], column bit set = pressed */
    bool pwrkey, powered_off;
    bool trace;
    tr_ent *tr;
    int ntr;
    u32 unmapped;
    struct hle *hle; /* phone simulation layer, NULL when the firmware is not recognised */
} msm;
msm *msm_new(void);
bool msm_load(msm *m, const char *path);
void msm_reset(msm *m);
void msm_power_cycle(msm *m);
bool msm_powered(const msm *m); /* false once the firmware has released PS_HOLD */
u64 msm_run(msm *m, u64 insns);
void msm_power_key(msm *m, bool down);
void msm_key(msm *m, int code, bool down); /* firmware key code (table at 0x24baa8) */
void msm_gpio_in(msm *m, int group, int bit, bool level);
#endif
