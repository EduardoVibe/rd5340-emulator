/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "msm6025.h"
#include "hle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- tracing (only active with --trace) ---------- */
static void tr(msm *m, u32 a, int sz, int wr, u32 v) {
    if (!m->trace)
        return;
    for (int i = m->ntr - 1; i >= 0; i--) {
        tr_ent *e = &m->tr[i];
        if (e->a == a && e->pc == m->cpu.cur && e->wr == wr && e->sz == sz) {
            e->n++;
            e->last = v;
            return;
        }
    }
    if (m->ntr < 20000)
        m->tr[m->ntr++] = (tr_ent){m->cpu.cur, a, v, (u8)sz, (u8)wr, 1, m->cpu.insns};
}
/* ---------- interrupts ---------- */
static void irq_update(msm *m) {
    if ((m->gst[0] & m->gen[0]) || (m->gst[1] & m->gen[1]))
        m->int1 |= 0x40;
    if ((m->gst[2] & m->gen[2]) || (m->gst[3] & m->gen[3]))
        m->int1 |= 0x10;
    m->cpu.irq_line = (m->int0 & m->en0) || (m->int1 & m->en1);
}
static const u32 gmask[4] = {0xffffffffu, 0x7ff, 0xffff, 0xff};
/* detection: gdet=1 edge, 0 level; gpol=1 high/rising, 0 low/falling */
static void gpio_eval(msm *m, int g, u32 old) {
    u32 now = m->gin[g], rise = now & ~old, fall = old & ~now, p = m->gpol[g], d = m->gdet[g];
    m->gst[g] |= ((rise & p) | (fall & ~p)) & d & gmask[g];
    m->gst[g] |= ((now & p) | (~now & ~p)) & ~d & gmask[g] & m->gen[g];
    irq_update(m);
}
void msm_gpio_in(msm *m, int g, int b, bool l) {
    u32 o = m->gin[g];
    if (l)
        m->gin[g] |= 1u << b;
    else
        m->gin[g] &= ~(1u << b);
    gpio_eval(m, g, o);
}

/* ---------- PMIC PM6610 (SBI slave): IRQ block only, derived from the table at 0x1402a3d0 ---------- */
static const int PMIC_ID = 0x38;
static const struct {
    u8 bit, st, rt, mask;
} pmblk[7] = {{0x02, 0x31, 0x3f, 0x38}, {0x04, 0x32, 0x40, 0x39}, {0x08, 0x33, 0x41, 0x3a},
              {0x10, 0x34, 0x42, 0x3b}, {0x20, 0x35, 0x43, 0x3c}, {0x40, 0x36, 0x44, 0x3d},
              {0x80, 0x37, 0x45, 0x3e}};
static void pmic_update(msm *m) {
    u8 *r = m->sbi[PMIC_ID];
    u8 mst = 0;
    for (int i = 0; i < 7; i++)
        r[pmblk[i].st] |= r[pmblk[i].rt]; /* status is level sensitive */
    for (int i = 0; i < 7; i++)
        if (r[pmblk[i].st] & ~r[pmblk[i].mask])
            mst |= pmblk[i].bit;
    r[0x30] = mst;
    msm_gpio_in(m, 2, 0, mst == 0); /* active-low line */
}
static void pmic_irq(msm *m, int blk, u8 bit, bool level) {
    u8 *r = m->sbi[PMIC_ID];
    if (level)
        r[pmblk[blk].rt] |= bit;
    else
        r[pmblk[blk].rt] &= ~bit;
    r[pmblk[blk].st] |= bit;
    pmic_update(m);
}
void msm_power_key(msm *m, bool dn) {
    if (m->pwrkey == dn)
        return;
    m->pwrkey = dn;
    u8 *r = m->sbi[PMIC_ID];
    if (dn) {
        r[0x41] = (r[0x41] | 8) & ~4;
        pmic_irq(m, 2, 8, true);
    } else {
        r[0x41] = (r[0x41] & ~8) | 4;
        pmic_irq(m, 2, 4, true);
    }
}
static void sbi_go(msm *m) {
    for (int i = 0; i < m->sbi_n; i++) {
        u32 c = m->sbi_cmd[i];
        u32 rg = (c >> 8) & 0x7f;
        if (c & 0x8000)
            m->sbi_rsp[i] = m->sbi[m->sbi_id][rg];
        else if ((int)m->sbi_id == PMIC_ID && rg >= 0x31 && rg <= 0x37) {
            m->sbi[m->sbi_id][rg] &= ~(u8)c;
            pmic_update(m);
        } else {
            m->sbi[m->sbi_id][rg] = (u8)c;
            if ((int)m->sbi_id == PMIC_ID)
                pmic_update(m);
        }
        if (m->trace)
            fprintf(stderr, "SBI %llu id=%02x %s r%02x=%02x pc=%x lr=%x\n", (unsigned long long)m->cpu.insns,
                    m->sbi_id, c & 0x8000 ? "R" : "W", rg, c & 0x8000 ? m->sbi_rsp[i] : c & 0xff, m->cpu.cur,
                    m->cpu.r[14]);
    }
    m->sbi_n = 0;
    m->int0 |= 0x10000;
    irq_update(m);
}
/* ---------- Spansion NOR flash (AMD command set, x16) ---------- */
enum { F_READ, F_U1, F_U2, F_PROG, F_E1, F_E2, F_E3, F_ID, F_CFI, F_BYP, F_BPROG };
static u16 flash_rd(msm *m, u32 a) {
    if (m->fstate == F_ID) {
        switch ((a >> 1) & 0xff) {
        case 0: return 0x0001;
        case 1: return 0x227e;
        case 0xe: return 0x2202;
        case 0xf: return 0x2201;
        default: return 0;
        }
    }
    u16 v;
    memcpy(&v, m->flash + a, 2);
    return v;
}
static void flash_wr(msm *m, u32 a, u16 v) {
    u32 w = (a >> 1) & 0x7ff;
    u16 o; /* only A0-A10 are decoded */
    switch (m->fstate) {
    case F_PROG:
    case F_BPROG:
        memcpy(&o, m->flash + a, 2);
        o &= v;
        memcpy(m->flash + a, &o, 2);
        m->flash_writes++;
        m->fstate = m->fstate == F_PROG ? F_READ : F_BYP;
        return;
    case F_BYP:
        if (v == 0xa0)
            m->fstate = F_BPROG;
        else if ((v & 0xff) == 0 && v == 0)
            m->fstate = F_READ;
        return;
    case F_U1: m->fstate = (w == 0x2aa && (v & 0xff) == 0x55) ? F_U2 : F_READ; return;
    case F_U2:
        v &= 0xff;
        m->fstate = v == 0xa0 ? F_PROG : v == 0x80 ? F_E1 : v == 0x90 ? F_ID : v == 0x20 ? F_BYP : F_READ;
        return;
    case F_E1: m->fstate = (v & 0xff) == 0xaa ? F_E2 : F_READ; return;
    case F_E2: m->fstate = (v & 0xff) == 0x55 ? F_E3 : F_READ; return;
    case F_E3:
        if ((v & 0xff) == 0x30) {
            u32 s = a & ~0xffffu, n = 0x10000;
            if (a < 0x10000 || a >= 0x7f0000) {
                s = a & ~0x1fffu;
                n = 0x2000;
            }
            memset(m->flash + s, 0xff, n);
            m->flash_writes++;
            if (m->trace)
                fprintf(stderr, "FLASH erase %x+%x pc=%x\n", s, n, m->cpu.cur);
        }
        m->fstate = F_READ;
        return;
    default:
        v &= 0xff;
        if (v == 0xf0)
            m->fstate = F_READ;
        else if (v == 0xaa && w == 0x555)
            m->fstate = F_U1;
        else if (v == 0x98)
            m->fstate = F_CFI;
        return;
    }
}
/* ---------- LCD 128x128x16 (Epson S1D15G-style commands: 15/75/5C) ---------- */
static void lcd_cmd(msm *m, u8 c) {
    m->lcd.cmd = c;
    m->lcd.n = 0;
    if (c == 0xaf)
        m->lcd.on = true;
    else if (c == 0xae)
        m->lcd.on = false;
    else if (c == 0x5c || c == 0x5d) {
        m->lcd.x = m->lcd.x0;
        m->lcd.y = m->lcd.y0;
        m->lcd.frames++;
    }
    if (m->trace && c != 0x5c && c != 0x15 && c != 0x75)
        fprintf(stderr, "LCD cmd %02x pc=%x\n", c, m->cpu.cur);
}
static void lcd_dat(msm *m, u16 v) {
    switch (m->lcd.cmd) {
    case 0x15:
        if (m->lcd.n++ == 0)
            m->lcd.x = m->lcd.x0 = (u8)v;
        else
            m->lcd.x1 = (u8)v;
        break;
    case 0x75:
        if (m->lcd.n++ == 0)
            m->lcd.y = m->lcd.y0 = (u8)v;
        else
            m->lcd.y1 = (u8)v;
        break;
    case 0x5c:
        if (m->lcd.x < 132 && m->lcd.y < 132)
            m->lcd.fb[m->lcd.y * 132 + m->lcd.x] = v;
        m->lcd.writes++;
        if (m->lcd.x++ >= m->lcd.x1) {
            m->lcd.x = m->lcd.x0;
            if (m->lcd.y++ >= m->lcd.y1)
                m->lcd.y = m->lcd.y0;
        }
        break;
    default:
        if (m->trace)
            fprintf(stderr, "LCD   data %02x\n", v);
    }
}
/* ---------- 6x4 keypad: columns = GPIO output enables (OE), rows = 0x09000070 ---------- */
#define KEYTAB 0x24baa8u
static u32 rd32(u8 *p) {
    u32 v;
    memcpy(&v, p, 4);
    return v;
}
static u32 key_rows(msm *m) {
    u32 oe2 = rd32(m->hw9), oe3 = rd32(m->hw9 + 4), oe0 = rd32(m->hw3 + 0x6f4), r = 0xf;
    for (int c = 0; c < 6; c++) {
        u8 *t = m->flash + KEYTAB + 0x18 + 12 * c;
        if ((oe2 & rd32(t) & 0xc000) || (oe3 & rd32(t + 4) & 7) || (oe0 & rd32(t + 8) & 0x200000))
            for (int i = 0; i < 4; i++)
                if (m->keys[i] & (1 << c))
                    r &= ~(1u << i);
    }
    return 0xf0 | r;
}
void msm_key(msm *m, int code, bool dn) {
    if (code == 0x51) {
        msm_power_key(m, dn);
        return;
    }
    for (int i = 0; i < 24; i++)
        if (m->flash[KEYTAB + i] == code && code) {
            if (dn)
                m->keys[i / 6] |= (u8)(1 << (i % 6));
            else
                m->keys[i / 6] &= (u8) ~(1 << (i % 6));
            return;
        }
}
/* ---------- registers ---------- */
static u32 shadow(u8 *p, u32 mask, u32 a, int sz) {
    u32 v = 0;
    memcpy(&v, p + (a & mask), (size_t)sz);
    return v;
}
static u32 hw_r(msm *m, u32 a, int sz) {
    u32 v = 0;
    if ((a >> 16) == 0x0300) {
        switch (a & 0xffff) {
        case 0x0a00: v = 0; break; /* SBI idle */
        case 0x0a0c: v = m->sbi_rsp[0]; break;
        case 0x0a10: v = m->sbi_rsp[1]; break;
        case 0x0a14: v = m->sbi_rsp[2]; break;
        case 0x0a80: v = m->int0; break;
        case 0x0a84: v = m->int1; break;
        case 0x0a88: v = m->gst[0]; break;
        case 0x0a8c: v = m->gst[1]; break;
        case 0x0720: v = m->gin[0]; break;
        case 0x0724: v = m->gin[1]; break;
        case 0x0740:
            v = (u32)((m->cpu.cycles * 32768 / CPU_HZ) & 0xff);
            break; /* tick counter (sleep clock) */
        case 0x075c:
            v = 0x50f1;
            break; /* chip revision: decodes to 0xF051 (INFERRED from the firmware checks) */
        case 0x0b14: v = 0x0c; break; /* UART1 SR: TXRDY|TXEMT */
        case 0x0c54: v = 0x0c; break;
        default: v = 0;
        }
    } else if ((a >> 12) == 0x09000) {
        switch (a & 0xfff) {
        case 0x60: v = m->gin[2]; break;
        case 0x64: v = m->gin[3]; break;
        case 0x68: v = m->gst[2]; break;
        case 0x6c: v = m->gst[3]; break;
        case 0x70: v = key_rows(m); break;
        default: v = 0;
        }
    } else if ((a >> 12) == 0x0a000)
        v = shadow(m->hwA, 0xfff, a, sz);
    else {
        m->unmapped++;
    }
    tr(m, a, sz, 0, v);
    return v;
}
static void hw_w(msm *m, u32 a, u32 v, int sz) {
    tr(m, a, sz, 1, v);
    u32 o;
    if ((a >> 16) == 0x0300) {
        memcpy(m->hw3 + (a & 0xffff), &v, (size_t)sz);
        switch (a & 0xffff) {
        case 0x0a04: m->sbi_id = v & 0x3f; break;
        case 0x0a0c:
            if (m->sbi_n < 3)
                m->sbi_cmd[m->sbi_n++] = v & 0xffff;
            break;
        case 0x0a10:
            if (v & 1)
                sbi_go(m);
            break;
        case 0x0a80:
            m->int0 &= ~v;
            irq_update(m);
            break;
        case 0x0a84:
            m->int1 &= ~v;
            irq_update(m);
            break;
        case 0x0a94:
            m->en0 = v;
            irq_update(m);
            break;
        case 0x0a98:
            m->en1 = v & 0xff;
            irq_update(m);
            break;
        case 0x0a88:
            m->gst[0] &= ~v;
            gpio_eval(m, 0, m->gin[0]);
            break;
        case 0x0a8c:
            m->gst[1] &= ~v;
            gpio_eval(m, 1, m->gin[1]);
            break;
        case 0x0aa4:
            m->gen[0] = v;
            gpio_eval(m, 0, m->gin[0]);
            break;
        case 0x0aa8:
            m->gen[1] = v;
            gpio_eval(m, 1, m->gin[1]);
            break;
        case 0x0ab0: m->gpol[0] = v; break;
        case 0x0ab4: m->gpol[1] = v; break;
        case 0x0710: m->gdet[0] = v; break;
        case 0x0714: m->gdet[1] = v; break;
        case 0x0b1c: break;
        case 0x0b18:
            if (m->uart_n[0] < 65535)
                m->uart_tx[0][m->uart_n[0]++] = (u8)v;
            break;
        }
    } else if ((a >> 12) == 0x09000) {
        memcpy(m->hw9 + (a & 0xfff), &v, (size_t)sz);
        switch (a & 0xfff) {
        case 0x28:
            m->gst[2] &= ~v;
            o = m->gin[2];
            gpio_eval(m, 2, o);
            break;
        case 0x2c:
            m->gst[3] &= ~v;
            gpio_eval(m, 3, m->gin[3]);
            break;
        case 0x20:
            m->gen[2] = v;
            gpio_eval(m, 2, m->gin[2]);
            break;
        case 0x24:
            m->gen[3] = v;
            gpio_eval(m, 3, m->gin[3]);
            break;
        case 0x18: m->gpol[2] = v; break;
        case 0x1c: m->gpol[3] = v; break;
        case 0x10: m->gdet[2] = v; break;
        case 0x14: m->gdet[3] = v; break;
        }
    } else if ((a >> 12) == 0x0a000)
        memcpy(m->hwA + (a & 0xfff), &v, (size_t)sz);
    else if ((a & ~3u) == 0x1c000000) {
        if (a & 2)
            lcd_dat(m, (u16)v);
        else
            lcd_cmd(m, (u8)v);
    } else if ((a >> 16) != 0x08c0)
        m->unmapped++;
}
/* ---------- bus ---------- */
#define M ((msm *)x)
static inline u8 *fast(msm *m, u32 a) {
    if (a - RAM_BASE < RAM_SIZE)
        return m->ram + (a - RAM_BASE);
    if (a < FLASH_SIZE && m->fstate != F_ID && m->fstate != F_CFI)
        return m->flash + a;
    return 0;
}
static inline u8 *code(msm *m, u32 a) {
    if (a < FLASH_SIZE)
        return m->flash + a;
    if (a - RAM_BASE < RAM_SIZE)
        return m->ram + (a - RAM_BASE);
    return 0;
}
u32 bus_fetch32(void *x, u32 a) {
    u8 *p = code(M, a);
    u32 v = 0;
    if (p)
        memcpy(&v, p, 4);
    return v;
}
u32 bus_fetch16(void *x, u32 a) {
    u8 *p = code(M, a);
    u16 v = 0;
    if (p)
        memcpy(&v, p, 2);
    return v;
}
u32 bus_r32(void *x, u32 a) {
    u8 *p = fast(M, a);
    if (p) {
        u32 v;
        memcpy(&v, p, 4);
        return v;
    }
    if (a < FLASH_SIZE)
        return flash_rd(M, a) | ((u32)flash_rd(M, a + 2) << 16);
    return hw_r(M, a, 4);
}
u32 bus_r16(void *x, u32 a) {
    u8 *p = fast(M, a);
    if (p) {
        u16 v;
        memcpy(&v, p, 2);
        return v;
    }
    if (a < FLASH_SIZE)
        return flash_rd(M, a);
    return hw_r(M, a, 2) & 0xffff;
}
u32 bus_r8(void *x, u32 a) {
    u8 *p = fast(M, a);
    if (p)
        return *p;
    if (a < FLASH_SIZE)
        return (flash_rd(M, a & ~1u) >> ((a & 1) * 8)) & 0xff;
    return hw_r(M, a, 1) & 0xff;
}
void bus_w32(void *x, u32 a, u32 v) {
    if (a - RAM_BASE < RAM_SIZE) {
        memcpy(M->ram + (a - RAM_BASE), &v, 4);
        return;
    }
    if (a < FLASH_SIZE) {
        flash_wr(M, a, (u16)v);
        flash_wr(M, a + 2, (u16)(v >> 16));
        return;
    }
    hw_w(M, a, v, 4);
}
void bus_w16(void *x, u32 a, u32 v) {
    if (a - RAM_BASE < RAM_SIZE) {
        u16 w = (u16)v;
        memcpy(M->ram + (a - RAM_BASE), &w, 2);
        return;
    }
    if (a < FLASH_SIZE) {
        flash_wr(M, a, (u16)v);
        return;
    }
    hw_w(M, a, v, 2);
}
void bus_w8(void *x, u32 a, u32 v) {
    if (a - RAM_BASE < RAM_SIZE) {
        M->ram[a - RAM_BASE] = (u8)v;
        return;
    }
    if (a < FLASH_SIZE)
        return;
    hw_w(M, a, v, 1);
}

msm *msm_new(void) {
    msm *m = calloc(1, sizeof *m);
    m->flash = malloc(FLASH_SIZE + 4);
    memset(m->flash, 0xff, FLASH_SIZE + 4);
    m->ram = calloc(1, RAM_SIZE + 4);
    m->tr = calloc(20000, sizeof(tr_ent));
    m->cpu.ctx = m;
    return m;
}
bool msm_load(msm *m, const char *p) {
    FILE *f = fopen(p, "rb");
    if (!f)
        return false;
    m->flash_img = (u32)fread(m->flash, 1, FLASH_SIZE, f);
    fclose(f);
    return m->flash_img >= 0x400000;
}
void msm_reset(msm *m) {
    arm7_reset(&m->cpu);
    m->gin[0] = 0xffffffffu & ~(1u << 17); /* bit17: headset not plugged in */
    m->gin[1] = 0x7ff;
    m->gin[2] = 0xffff;
    m->gin[3] = 0xff;
    m->next_tick = TICK_CYC;
    m->fstate = F_READ;
    m->sbi[PMIC_ID][0x41] = 4;
}
/* Removes and returns power: everything is cleared except the flash and the simulation settings. */
void msm_power_cycle(msm *m) {
    msm old = *m;
    memset(m, 0, sizeof *m);
    m->flash = old.flash;
    m->ram = old.ram;
    m->flash_img = old.flash_img;
    m->flash_writes = old.flash_writes;
    m->trace = old.trace;
    m->tr = old.tr;
    m->hle = old.hle;
    m->cpu.ctx = m;
    memset(m->ram, 0, RAM_SIZE);
    msm_reset(m);
    hle_reset(m);
}
u64 msm_run(msm *m, u64 n) {
    u64 e = m->cpu.insns + n;
    while (m->cpu.insns < e) {
        if (m->hle)
            hle_check(m);
        arm7_step(&m->cpu);
        if (m->cpu.cycles >= m->next_tick) {
            m->next_tick += TICK_CYC;
            m->int0 |= 0x200;
            irq_update(m);
            if (m->hle)
                hle_tick(m);
        }
    }
    return m->cpu.insns;
}
bool msm_powered(const msm *m) { return m->cpu.insns < 1000000 || m->hw9[8] & 8; }
