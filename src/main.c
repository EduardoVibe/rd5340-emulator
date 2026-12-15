/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* RD5340 emulator - command-line interface */
#include "hle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void save_ppm(msm *m, const char *ppm) {
    FILE *f = fopen(ppm, "wb");
    fprintf(f, "P6 128 128 255\n");
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            u16 v = m->lcd.fb[y * 132 + x];
            u8 c[3] = {(u8)((v >> 11) * 255 / 31), (u8)(((v >> 5) & 63) * 255 / 63),
                       (u8)((v & 31) * 255 / 31)};
            fwrite(c, 1, 3, f);
        }
    fclose(f);
}
int main(int ac, char **av) {
    const char *fw = 0, *dump = 0, *ppm = 0, *shots = 0, *save = 0;
    u64 hold = 3000000;
    u64 n = 50000000, pk = 0, pu = 0;
    bool t = false, sim = false;
    u32 bp[16];
    int nb = 0;
    static u64 evt[256][2];
    int ne = 0;
    for (int i = 1; i < ac; i++) {
        if (!strcmp(av[i], "--run"))
            n = strtoull(av[++i], 0, 0);
        else if (!strcmp(av[i], "--trace"))
            t = true;
        else if (!strcmp(av[i], "--sim"))
            sim = true;
        else if (!strcmp(av[i], "--dump"))
            dump = av[++i];
        else if (!strcmp(av[i], "--power")) {
            pk = strtoull(av[++i], 0, 0);
            pu = strtoull(av[++i], 0, 0);
        } else if (!strcmp(av[i], "--log"))
            bp[nb++] = (u32)strtoul(av[++i], 0, 16);
        else if (!strcmp(av[i], "--key")) {
            evt[ne][0] = strtoull(av[++i], 0, 0);
            evt[ne++][1] = strtoull(av[++i], 0, 16);
        } else if (!strcmp(av[i], "--save"))
            save = av[++i];
        else if (!strcmp(av[i], "--hold"))
            hold = strtoull(av[++i], 0, 0);
        else if (!strcmp(av[i], "--shots"))
            shots = av[++i];
        else if (!strcmp(av[i], "--ppm"))
            ppm = av[++i];
        else
            fw = av[i];
    }
    msm *m = msm_new();
    if (!fw || !msm_load(m, fw)) {
        fprintf(
            stderr,
            "usage: rd5340 [--run N] [--sim] [--trace] [--power PRESS RELEASE] [--key T CODE] [--hold N] "
            "[--log PC]\n"
            "              [--ppm lcd.ppm] [--shots DIR] [--dump ram.bin] [--save flash.bin] firmware.bin\n"
            "times are in instructions; key codes and PCs are hex\n");
        return 1;
    }
    m->trace = t;
    msm_reset(m);
    if (sim && !hle_attach(m))
        fprintf(stderr, "unknown firmware: running without the simulation layer\n");
    static u32 h[64];
    int hi = 0;
    u32 lw = 0;
    u64 lt = 0;
    int sn = 0;
    while (m->cpu.insns < n) {
        if (shots && m->lcd.writes != lw && m->cpu.insns - lt > 200000) {
            if (lt && sn < 200) {
                char b[256];
                snprintf(b, 256, "%s/%03d_%llu.ppm", shots, sn++, (unsigned long long)m->cpu.insns);
                save_ppm(m, b);
            }
            lw = m->lcd.writes;
            lt = m->cpu.insns;
        }
        for (int i = 0; i < ne; i++) {
            if (m->cpu.insns == evt[i][0])
                msm_key(m, (int)evt[i][1], true);
            if (m->cpu.insns == evt[i][0] + hold)
                msm_key(m, (int)evt[i][1], false);
        }
        if (pu && m->cpu.insns == pk)
            msm_power_key(m, true);
        if (pu && m->cpu.insns == pu)
            msm_power_key(m, false);
        u32 p = m->cpu.r[15];
        msm_run(m, 1);
        u32 q = m->cpu.r[15];
        if (q - p > 4)
            h[hi++ & 63] = p;
        if (p == 0x86632 || p == 0x8648a) {
            u32 f = m->cpu.r[1], g = m->cpu.r[2];
            printf("%s %llu: %s line %u: %s (lr=%x)\n", p == 0x86632 ? "ERR_FATAL" : "ERR",
                   (unsigned long long)m->cpu.insns, f < 0x400000 ? (char *)m->flash + f : "?",
                   p == 0x86632 ? (m->cpu.r[0] >> 16) : m->cpu.r[0] & 0xffff,
                   p == 0x86632 && g < 0x400000 ? (char *)m->flash + g : "", m->cpu.r[14]);
            if (p == 0x86632)
                break;
        }
        for (int i = 0; i < nb; i++)
            if (p == bp[i])
                fprintf(stderr, "@%x %llu r0=%x r1=%x r2=%x r3=%x r4=%x lr=%x sp=%x\n", p,
                        (unsigned long long)m->cpu.insns, m->cpu.r[0], m->cpu.r[1], m->cpu.r[2], m->cpu.r[3],
                        m->cpu.r[4], m->cpu.r[14], m->cpu.r[13]);
        if ((q >= FLASH_SIZE && q - RAM_BASE >= RAM_SIZE) || q == 4 || q == 0xc || q == 0x10) {
            printf("EXCEPTION pc=%x coming from %x lr=%x\n", q, p, m->cpu.r[14]);
            break;
        }
    }
    for (int i = 0; i < m->ntr; i++) {
        tr_ent *e = &m->tr[i];
        printf("%10llu pc=%06x %s%d %08x =%x x%llu\n", (unsigned long long)e->first, e->pc, e->wr ? "W" : "R",
               e->sz * 8, e->a, e->last, (unsigned long long)e->n);
    }
    arm7 *c = &m->cpu;
    printf("pc=%x cpsr=%x lr=%x sp=%x insns=%llu flash_wr=%u en0=%x en1=%x int0=%x\njumps:", c->r[15],
           c->cpsr, c->r[14], c->r[13], (unsigned long long)c->insns, m->flash_writes, m->en0, m->en1,
           m->int0);
    for (int i = 32; i < 64; i++)
        printf(" %x", h[(hi + i) & 63]);
    puts("");
    if (m->uart_n[0]) {
        printf("UART1 %u bytes: ", m->uart_n[0]);
        for (u32 i = 0; i < m->uart_n[0] && i < 200; i++)
            printf("%02x ", m->uart_tx[0][i]);
        puts("");
    }
    printf("LCD: %u pixels, %u windows, on=%d\n", m->lcd.writes, m->lcd.frames, m->lcd.on);
    if (save) {
        FILE *f = fopen(save, "wb");
        fwrite(m->flash, 1, 0x800000, f);
        fclose(f);
    }
    u32 ps;
    memcpy(&ps, m->hw9 + 8, 4);
    printf("cycles=%llu PS_HOLD=%u\n", (unsigned long long)m->cpu.cycles, (ps >> 3) & 1);
    if (ppm)
        save_ppm(m, ppm);
    if (dump) {
        FILE *f = fopen(dump, "wb");
        fwrite(m->ram, 1, RAM_SIZE, f);
        fclose(f);
    }
    return 0;
}
