/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "arm7.h"
#include <string.h>

static int bank(u32 m) {
    switch (m & 0x1f) {
    case M_FIQ: return 1;
    case M_IRQ: return 2;
    case M_SVC: return 3;
    case M_ABT: return 4;
    case M_UND: return 5;
    default: return 0;
    }
}

static void switch_mode(arm7 *c, u32 nm) {
    int o = bank(c->cpsr), n = bank(nm);
    if (o == n)
        return;
    c->b13[o] = c->r[13];
    c->b14[o] = c->r[14];
    if (o == 1) {
        memcpy(c->fiq8, &c->r[8], 20);
        memcpy(&c->r[8], c->usr8, 20);
    }
    if (n == 1) {
        memcpy(c->usr8, &c->r[8], 20);
        memcpy(&c->r[8], c->fiq8, 20);
    }
    c->r[13] = c->b13[n];
    c->r[14] = c->b14[n];
}
void arm7_set_cpsr(arm7 *c, u32 v) {
    v |= 0x10;
    switch_mode(c, v);
    c->cpsr = v;
}

void arm7_exception(arm7 *c, u32 vec, u32 mode, u32 lr, bool fm) {
    u32 old = c->cpsr;
    arm7_set_cpsr(c, (old & ~0x3fu) | mode | F_I | (fm ? F_F : 0));
    c->spsr[bank(mode)] = old;
    c->r[14] = lr;
    c->r[15] = vec;
}
void arm7_reset(arm7 *c) {
    void *x = c->ctx;
    memset(c, 0, sizeof *c);
    c->ctx = x;
    c->cpsr = M_SVC | F_I | F_F;
}

#define FLAG(f) ((c->cpsr & (f)) != 0)
static inline void setnz(arm7 *c, u32 r) { c->cpsr = (c->cpsr & ~(F_N | F_Z)) | (r & F_N) | (r ? 0 : F_Z); }
static inline void setc(arm7 *c, int v) {
    if (v)
        c->cpsr |= F_C;
    else
        c->cpsr &= ~F_C;
}
static inline void setv(arm7 *c, int v) {
    if (v)
        c->cpsr |= F_V;
    else
        c->cpsr &= ~F_V;
}
static inline u32 adc_(arm7 *c, u32 a, u32 b, u32 ci, bool s) {
    u64 t = (u64)a + b + ci;
    u32 r = (u32)t;
    if (s) {
        setnz(c, r);
        setc(c, (t >> 32) & 1);
        setv(c, (~(a ^ b) & (a ^ r)) >> 31);
    }
    return r;
}
static inline bool cond(u32 f, u32 cc) {
    bool n = f >> 31, z = (f >> 30) & 1, C = (f >> 29) & 1, v = (f >> 28) & 1;
    switch (cc) {
    case 0: return z;
    case 1: return !z;
    case 2: return C;
    case 3: return !C;
    case 4: return n;
    case 5: return !n;
    case 6: return v;
    case 7: return !v;
    case 8: return C && !z;
    case 9: return !C || z;
    case 10: return n == v;
    case 11: return n != v;
    case 12: return !z && n == v;
    case 13: return z || n != v;
    case 14: return true;
    default: return false;
    }
}
static u32 shift(u32 v, u32 type, u32 n, bool imm, u32 *co) { /* *co comes in holding the current C flag */
    if (imm && n == 0) {
        if (type == 0)
            return v;
        if (type == 3) {
            u32 o = *co;
            *co = v & 1;
            return (o << 31) | (v >> 1);
        }
        n = 32;
    }
    if (n == 0)
        return v;
    switch (type) {
    case 0:
        if (n < 32) {
            *co = (v >> (32 - n)) & 1;
            return v << n;
        }
        *co = n == 32 ? (v & 1) : 0;
        return 0;
    case 1:
        if (n < 32) {
            *co = (v >> (n - 1)) & 1;
            return v >> n;
        }
        *co = n == 32 ? (v >> 31) : 0;
        return 0;
    case 2:
        if (n < 32) {
            *co = (v >> (n - 1)) & 1;
            return (u32)((s32)v >> n);
        }
        *co = v >> 31;
        return (u32)((s32)v >> 31);
    default:
        n &= 31;
        if (!n) {
            *co = v >> 31;
            return v;
        }
        *co = (v >> (n - 1)) & 1;
        return (v >> n) | (v << (32 - n));
    }
}
static inline u32 ld32(arm7 *c, u32 a) {
    u32 v = bus_r32(c->ctx, a & ~3u);
    u32 s = (a & 3) * 8;
    return s ? (v >> s) | (v << (32 - s)) : v;
}
static inline u32 ld16(arm7 *c, u32 a) {
    u32 v = bus_r16(c->ctx, a & ~1u);
    return (a & 1) ? (v >> 8) | (v << 24) : v;
}
static inline u32 lds16(arm7 *c, u32 a) {
    if (a & 1)
        return (u32)(s32)(int8_t)bus_r8(c->ctx, a);
    return (u32)(s32)(int16_t)bus_r16(c->ctx, a);
}

static void data_abort(arm7 *c) {
    c->abort_req = false;
    arm7_exception(c, 0x10, M_ABT, c->cur + 8, false);
}
static void undef(arm7 *c) { arm7_exception(c, 0x04, M_UND, c->r[15], false); }

/* ---- block transfers, shared by ARM and Thumb ---- */
static void block(arm7 *c, u32 rn, u32 list, bool pre, bool up, bool sbit, bool wb, bool load, u32 pcstore) {
    u32 base = c->r[rn], n = (u32)__builtin_popcount(list);
    if (!list) {
        list = 0x8000;
        n = 16;
    }
    u32 a = up ? base : base - 4 * n, nb = up ? base + 4 * n : base - 4 * n;
    if (pre == up)
        a += 4;
    bool user = sbit && !(load && (list & 0x8000));
    int bk = bank(c->cpsr);
    bool first = true;
    if (load) {
        if (wb)
            c->r[rn] = nb;
        for (int i = 0; i < 16; i++)
            if (list & (1u << i)) {
                u32 v = bus_r32(c->ctx, a & ~3u);
                a += 4;
                if (i == 15) {
                    c->r[15] = v & ~1u;
                    if (sbit) {
                        arm7_set_cpsr(c, c->spsr[bk]);
                    }
                    c->r[15] &= FLAG(F_T) ? ~1u : ~3u;
                } else if (user && bk == 1 && i >= 8 && i <= 12)
                    c->usr8[i - 8] = v;
                else if (user && bk && i == 13)
                    c->b13[0] = v;
                else if (user && bk && i == 14)
                    c->b14[0] = v;
                else
                    c->r[i] = v;
            }
        c->cycles += n + 2;
    } else {
        for (int i = 0; i < 16; i++)
            if (list & (1u << i)) {
                u32 v;
                if (i == 15)
                    v = pcstore;
                else if (user && bk == 1 && i >= 8 && i <= 12)
                    v = c->usr8[i - 8];
                else if (user && bk && i == 13)
                    v = c->b13[0];
                else if (user && bk && i == 14)
                    v = c->b14[0];
                else
                    v = c->r[i];
                bus_w32(c->ctx, a & ~3u, v);
                a += 4;
                if (first) {
                    first = false;
                    if (wb)
                        c->r[rn] = nb;
                }
            }
        c->cycles += n + 1;
    }
}

static void do_arm(arm7 *c, u32 op) {
    u32 *r = c->r;
    u32 pc = c->cur + 8;
#define R(n) ((n) == 15 ? pc : r[n])
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15;
    if (!cond(c->cpsr, op >> 28))
        return;
    switch ((op >> 25) & 7) {
    case 0:
        if ((op & 0x0ffffff0) == 0x012fff10) {
            u32 t = R(rm);
            if (t & 1) {
                c->cpsr |= F_T;
                r[15] = t & ~1u;
            } else
                r[15] = t & ~3u;
            c->cycles += 2;
            return;
        }
        if ((op & 0x90) == 0x90) {
            if ((op & 0x60) == 0) {
                if ((op & 0x0fc00000) == 0) { /* MUL/MLA */
                    u32 v = R(rm) * R((op >> 8) & 15);
                    if (op & (1u << 21))
                        v += R(rd);
                    r[rn] = v;
                    if (op & (1u << 20))
                        setnz(c, v);
                    c->cycles += 3;
                    return;
                }
                if ((op & 0x0f800000) == 0x00800000) { /* long multiplies */
                    u64 v;
                    if (op & (1u << 22))
                        v = (u64)((s64)(s32)R(rm) * (s32)R((op >> 8) & 15));
                    else
                        v = (u64)R(rm) * R((op >> 8) & 15);
                    if (op & (1u << 21))
                        v += ((u64)r[rn] << 32) | r[rd];
                    r[rd] = (u32)v;
                    r[rn] = (u32)(v >> 32);
                    if (op & (1u << 20))
                        c->cpsr = (c->cpsr & ~(F_N | F_Z)) | ((u32)(v >> 32) & F_N) | (v ? 0 : F_Z);
                    c->cycles += 4;
                    return;
                }
                if ((op & 0x0fb00ff0) == 0x01000090) { /* SWP */
                    u32 a = R(rn), v, s = R(rm);
                    if (op & (1u << 22)) {
                        v = bus_r8(c->ctx, a);
                        bus_w8(c->ctx, a, s & 0xff);
                    } else {
                        v = ld32(c, a);
                        bus_w32(c->ctx, a & ~3u, s);
                    }
                    r[rd] = v;
                    c->cycles += 3;
                    if (c->abort_req)
                        data_abort(c);
                    return;
                }
                undef(c);
                return;
            }
            { /* halfword / signed */
                u32 off = (op & (1u << 22)) ? ((op >> 4) & 0xf0) | (op & 15) : R(rm), base = R(rn);
                u32 m = (op & (1u << 23)) ? base + off : base - off, a = (op & (1u << 24)) ? m : base;
                bool wb = !(op & (1u << 24)) || (op & (1u << 21));
                u32 sh = (op >> 5) & 3;
                if (op & (1u << 20)) {
                    u32 v = sh == 1   ? ld16(c, a)
                            : sh == 2 ? (u32)(s32)(int8_t)bus_r8(c->ctx, a)
                                      : lds16(c, a);
                    if (c->abort_req) {
                        data_abort(c);
                        return;
                    }
                    if (wb)
                        r[rn] = m;
                    r[rd] = v;
                    c->cycles += 2;
                    if (rd == 15)
                        r[15] &= ~3u;
                } else {
                    if (sh != 1) {
                        undef(c);
                        return;
                    }
                    bus_w16(c->ctx, a & ~1u, (rd == 15 ? pc + 4 : r[rd]) & 0xffff);
                    if (c->abort_req) {
                        data_abort(c);
                        return;
                    }
                    if (wb)
                        r[rn] = m;
                    c->cycles += 1;
                }
                return;
            }
        }
        /* fallthrough */
    case 1: {
        u32 opc = (op >> 21) & 15;
        bool s = op & (1u << 20);
        if (!s && opc >= 8 && opc <= 11) { /* PSR */
            if ((op & 0x0fbf0fff) == 0x010f0000) {
                r[rd] = (op & (1u << 22)) ? c->spsr[bank(c->cpsr)] : c->cpsr;
                return;
            }
            if ((op & 0x0db0f000) == 0x0120f000) {
                u32 v;
                if (op & (1u << 25)) {
                    u32 n = (op >> 7) & 30;
                    v = op & 0xff;
                    v = n ? (v >> n) | (v << (32 - n)) : v;
                } else {
                    if (op & 0xff0) {
                        undef(c);
                        return;
                    }
                    v = R(rm);
                }
                u32 m = 0;
                if (op & (1u << 16))
                    m |= 0xff;
                if (op & (1u << 17))
                    m |= 0xff00;
                if (op & (1u << 18))
                    m |= 0xff0000;
                if (op & (1u << 19))
                    m |= 0xff000000u;
                if (op & (1u << 22)) {
                    int b = bank(c->cpsr);
                    if (b)
                        c->spsr[b] = (c->spsr[b] & ~m) | (v & m);
                } else {
                    if ((c->cpsr & 0x1f) == M_USR)
                        m &= 0xff000000u;
                    m &= ~F_T;
                    arm7_set_cpsr(c, (c->cpsr & ~m) | (v & m));
                }
                return;
            }
            undef(c);
            return;
        }
        u32 co = FLAG(F_C), b, a;
        if (op & (1u << 25)) {
            u32 n = (op >> 7) & 30;
            b = op & 0xff;
            if (n) {
                b = (b >> n) | (b << (32 - n));
                co = b >> 31;
            }
            a = R(rn);
        } else if (op & (1u << 4)) {
            u32 rs = R((op >> 8) & 15) & 0xff;
            u32 v = rm == 15 ? pc + 4 : r[rm];
            b = shift(v, (op >> 5) & 3, rs, false, &co);
            a = rn == 15 ? pc + 4 : r[rn];
            c->cycles++;
        } else {
            b = shift(R(rm), (op >> 5) & 3, (op >> 7) & 31, true, &co);
            a = R(rn);
        }
        u32 ci = FLAG(F_C), v = 0;
        bool wr = true, lg = false;
        bool sf = s && !(rd == 15);
        switch (opc) {
        case 0:
            v = a & b;
            lg = 1;
            break;
        case 1:
            v = a ^ b;
            lg = 1;
            break;
        case 2: v = adc_(c, a, ~b, 1, sf); break;
        case 3: v = adc_(c, b, ~a, 1, sf); break;
        case 4: v = adc_(c, a, b, 0, sf); break;
        case 5: v = adc_(c, a, b, ci, sf); break;
        case 6: v = adc_(c, a, ~b, ci, sf); break;
        case 7: v = adc_(c, b, ~a, ci, sf); break;
        case 8:
            v = a & b;
            lg = 1;
            wr = 0;
            break;
        case 9:
            v = a ^ b;
            lg = 1;
            wr = 0;
            break;
        case 10:
            adc_(c, a, ~b, 1, true);
            wr = 0;
            break;
        case 11:
            adc_(c, a, b, 0, true);
            wr = 0;
            break;
        case 12:
            v = a | b;
            lg = 1;
            break;
        case 13:
            v = b;
            lg = 1;
            break;
        case 14:
            v = a & ~b;
            lg = 1;
            break;
        default:
            v = ~b;
            lg = 1;
            break;
        }
        if (lg && (sf || (!wr))) {
            setnz(c, v);
            setc(c, co);
        }
        if (wr) {
            r[rd] = v;
            if (rd == 15) {
                if (s) {
                    int bk = bank(c->cpsr);
                    if (bk)
                        arm7_set_cpsr(c, c->spsr[bk]);
                }
                r[15] = v & (FLAG(F_T) ? ~1u : ~3u);
                c->cycles += 2;
            }
        }
        return;
    }
    case 3:
        if (op & (1u << 4)) {
            undef(c);
            return;
        } /* fallthrough */
    case 2: {
        u32 off;
        if (op & (1u << 25)) {
            u32 co = FLAG(F_C);
            off = shift(R(rm), (op >> 5) & 3, (op >> 7) & 31, true, &co);
        } else
            off = op & 0xfff;
        u32 base = R(rn), m = (op & (1u << 23)) ? base + off : base - off, a = (op & (1u << 24)) ? m : base;
        bool wb = !(op & (1u << 24)) || (op & (1u << 21));
        if (op & (1u << 20)) {
            u32 v = (op & (1u << 22)) ? bus_r8(c->ctx, a) : ld32(c, a);
            if (c->abort_req) {
                data_abort(c);
                return;
            }
            if (wb)
                r[rn] = m;
            r[rd] = v;
            c->cycles += 2;
            if (rd == 15) {
                r[15] &= ~3u;
                c->cycles += 2;
            }
        } else {
            u32 v = rd == 15 ? pc + 4 : r[rd];
            if (op & (1u << 22))
                bus_w8(c->ctx, a, v & 0xff);
            else
                bus_w32(c->ctx, a & ~3u, v);
            if (c->abort_req) {
                data_abort(c);
                return;
            }
            if (wb)
                r[rn] = m;
            c->cycles += 1;
        }
        return;
    }
    case 4:
        block(c, rn, op & 0xffff, op & (1u << 24), op & (1u << 23), op & (1u << 22), op & (1u << 21),
              op & (1u << 20), pc + 4);
        if (c->abort_req)
            data_abort(c);
        return;
    case 5:
        if (op & (1u << 24))
            r[14] = c->cur + 4;
        r[15] = pc + (u32)((s32)(op << 8) >> 6);
        c->cycles += 2;
        return;
    case 7:
        if ((op >> 24 & 15) == 15) {
            arm7_exception(c, 0x08, M_SVC, c->cur + 4, false);
            return;
        } /* fallthrough */
    default: undef(c); return;
    }
#undef R
}

static void do_thumb(arm7 *c, u32 op) {
    u32 *r = c->r;
    u32 pc = c->cur + 4;
    u32 rd = op & 7, rs = (op >> 3) & 7;
    switch (op >> 12) {
    case 0:
    case 1:
        if ((op >> 11) == 3) {
            u32 b = (op & 0x400) ? (op >> 6) & 7 : r[(op >> 6) & 7];
            r[rd] = (op & 0x200) ? adc_(c, r[rs], ~b, 1, true) : adc_(c, r[rs], b, 0, true);
        } else {
            u32 co = FLAG(F_C);
            u32 v = shift(r[rs], (op >> 11) & 3, (op >> 6) & 31, true, &co);
            r[rd] = v;
            setnz(c, v);
            setc(c, co);
        }
        return;
    case 2:
    case 3: {
        u32 d = (op >> 8) & 7, i = op & 0xff;
        switch ((op >> 11) & 3) {
        case 0:
            r[d] = i;
            setnz(c, i);
            break;
        case 1: adc_(c, r[d], ~i, 1, true); break;
        case 2: r[d] = adc_(c, r[d], i, 0, true); break;
        default: r[d] = adc_(c, r[d], ~i, 1, true);
        }
        return;
    }
    case 4:
        if (op & 0x800) {
            r[(op >> 8) & 7] = bus_r32(c->ctx, (pc & ~3u) + (op & 0xff) * 4);
            c->cycles += 2;
            if (c->abort_req)
                data_abort(c);
            return;
        }
        if (op & 0x400) {
            u32 d = (op & 7) | ((op >> 4) & 8), s = (op >> 3) & 15;
            u32 b = s == 15 ? pc : r[s], a = d == 15 ? pc : r[d];
            switch ((op >> 8) & 3) {
            case 0:
                if (d == 15) {
                    r[15] = (a + b) & ~1u;
                    c->cycles += 2;
                } else
                    r[d] = a + b;
                return;
            case 1: adc_(c, a, ~b, 1, true); return;
            case 2:
                if (d == 15) {
                    r[15] = b & ~1u;
                    c->cycles += 2;
                } else
                    r[d] = b;
                return;
            default:
                if (b & 1)
                    r[15] = b & ~1u;
                else {
                    c->cpsr &= ~F_T;
                    r[15] = b & ~3u;
                }
                c->cycles += 2;
                return;
            }
        }
        {
            u32 a = r[rd], b = r[rs], co = FLAG(F_C), v;
            switch ((op >> 6) & 15) {
            case 0: v = a & b; break;
            case 1: v = a ^ b; break;
            case 2:
                v = shift(a, 0, b & 0xff, false, &co);
                setc(c, co);
                c->cycles++;
                break;
            case 3:
                v = shift(a, 1, b & 0xff, false, &co);
                setc(c, co);
                c->cycles++;
                break;
            case 4:
                v = shift(a, 2, b & 0xff, false, &co);
                setc(c, co);
                c->cycles++;
                break;
            case 5: r[rd] = adc_(c, a, b, co, true); return;
            case 6: r[rd] = adc_(c, a, ~b, co, true); return;
            case 7:
                v = shift(a, 3, b & 0xff, false, &co);
                setc(c, co);
                c->cycles++;
                break;
            case 8: setnz(c, a & b); return;
            case 9: r[rd] = adc_(c, 0, ~b, 1, true); return;
            case 10: adc_(c, a, ~b, 1, true); return;
            case 11: adc_(c, a, b, 0, true); return;
            case 12: v = a | b; break;
            case 13:
                v = a * b;
                c->cycles += 3;
                break;
            case 14: v = a & ~b; break;
            default: v = ~b; break;
            }
            r[rd] = v;
            setnz(c, v);
            return;
        }
    case 5: {
        u32 a = r[rs] + r[(op >> 6) & 7];
        u32 v = 0;
        int k = (op >> 9) & 7;
        switch (k) {
        case 0: bus_w32(c->ctx, a & ~3u, r[rd]); break;
        case 1: bus_w16(c->ctx, a & ~1u, r[rd] & 0xffff); break;
        case 2: bus_w8(c->ctx, a, r[rd] & 0xff); break;
        case 3: v = (u32)(s32)(int8_t)bus_r8(c->ctx, a); break;
        case 4: v = ld32(c, a); break;
        case 5: v = ld16(c, a); break;
        case 6: v = bus_r8(c->ctx, a); break;
        default: v = lds16(c, a);
        }
        c->cycles += k < 3 ? 1 : 2;
        if (c->abort_req) {
            data_abort(c);
            return;
        }
        if (k >= 3)
            r[rd] = v;
        return;
    }
    case 6:
    case 7:
    case 8: {
        u32 i = (op >> 6) & 31;
        bool l = op & 0x800;
        u32 v = 0, t = op >> 12;
        u32 a = r[rs] + (t == 6 ? i * 4 : t == 7 ? i : i * 2);
        if (l)
            v = t == 6 ? ld32(c, a) : t == 7 ? bus_r8(c->ctx, a) : ld16(c, a);
        else if (t == 6)
            bus_w32(c->ctx, a & ~3u, r[rd]);
        else if (t == 7)
            bus_w8(c->ctx, a, r[rd] & 0xff);
        else
            bus_w16(c->ctx, a & ~1u, r[rd] & 0xffff);
        c->cycles += l ? 2 : 1;
        if (c->abort_req) {
            data_abort(c);
            return;
        }
        if (l)
            r[rd] = v;
        return;
    }
    case 9: {
        u32 d = (op >> 8) & 7, a = r[13] + (op & 0xff) * 4;
        if (op & 0x800) {
            u32 v = ld32(c, a);
            if (!c->abort_req)
                r[d] = v;
        } else
            bus_w32(c->ctx, a & ~3u, r[d]);
        c->cycles += 2;
        if (c->abort_req)
            data_abort(c);
        return;
    }
    case 10: {
        u32 i = (op & 0xff) * 4;
        r[(op >> 8) & 7] = (op & 0x800) ? r[13] + i : (pc & ~3u) + i;
        return;
    }
    case 11:
        if ((op & 0xf00) == 0) {
            u32 i = (op & 0x7f) * 4;
            r[13] = (op & 0x80) ? r[13] - i : r[13] + i;
            return;
        }
        if ((op & 0x600) == 0x400) {
            if (op & 0x800) { /* POP */
                u32 l = op & 0xff;
                if (op & 0x100)
                    l |= 0x8000;
                block(c, 13, l, false, true, false, true, true, 0);
            } else {
                u32 l = op & 0xff;
                if (op & 0x100)
                    l |= 0x4000;
                block(c, 13, l, true, false, false, true, false, 0);
            }
            if (c->abort_req) {
                data_abort(c);
            }
            return;
        }
        undef(c);
        return;
    case 12: {
        u32 n = (op >> 8) & 7;
        bool l = op & 0x800;
        block(c, n, op & 0xff, false, true, false, !(l && (op & (1u << n))), l, pc + 2);
        if (c->abort_req)
            data_abort(c);
        return;
    }
    case 13: {
        u32 cc = (op >> 8) & 15;
        if (cc == 15) {
            arm7_exception(c, 0x08, M_SVC, c->cur + 2, false);
            return;
        }
        if (cc == 14) {
            undef(c);
            return;
        }
        if (cond(c->cpsr, cc)) {
            r[15] = pc + (u32)((s32)(int8_t)(op & 0xff) * 2);
            c->cycles += 2;
        }
        return;
    }
    case 14:
        if (op & 0x800) {
            undef(c);
            return;
        }
        r[15] = pc + (u32)((s32)(op << 21) >> 20);
        c->cycles += 2;
        return;
    default:
        if (op & 0x800) {
            u32 t = r[14] + ((op & 0x7ff) << 1);
            r[14] = (c->cur + 2) | 1;
            r[15] = t & ~1u;
            c->cycles += 2;
        } else
            r[14] = pc + (u32)((s32)(op << 21) >> 9);
        return;
    }
}

void arm7_step(arm7 *c) {
    if (c->fiq_line && !(c->cpsr & F_F))
        arm7_exception(c, 0x1c, M_FIQ, c->r[15] + 4, true);
    else if (c->irq_line && !(c->cpsr & F_I))
        arm7_exception(c, 0x18, M_IRQ, c->r[15] + 4, false);
    c->cur = c->r[15];
    c->insns++;
    c->cycles++;
    if (c->cpsr & F_T) {
        u32 op = bus_fetch16(c->ctx, c->cur);
        c->r[15] = c->cur + 2;
        do_thumb(c, op);
    } else {
        u32 op = bus_fetch32(c->ctx, c->cur);
        c->r[15] = c->cur + 4;
        do_arm(c, op);
    }
}
