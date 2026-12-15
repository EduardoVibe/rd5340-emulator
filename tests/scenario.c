/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* Scripted run of the phone with the simulation layer on.
 *
 *   scenario RD534F11.bin STEP...
 *
 *   N          run N million instructions       key:XX      press a key (hex code)
 *   hold:XX    press without releasing          free:XX     release
 *   shot:FILE  save the screen as PPM           bars:N      signal, -1 = no service
 *   bat:N      battery percent                  chg:N       charger in (1) or out (0)
 *   ring:NUM   incoming call                    hangup:     the other party hangs up
 *   sms:TEXT   message from 9876543210          answer:N    0 answer, 1 no answer, 2 busy
 *   drain:N    battery speed                    cycle:      remove and return power
 *
 * Every simulation event is printed with its time in seconds. */
#include "../src/hle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int lights = -1, notes;
static void run(msm *m, u64 n) {
    for (u64 end = m->cpu.insns + n; m->cpu.insns < end;) {
        msm_run(m, 2000);
        sim_event e;
        while (hle_poll(m, &e)) {
            double t = (double)e.time / CPU_HZ;
            if (e.type == SIM_TONE)
                printf("%8.3f tone %u+%u Hz, %u ms, volume %u\n", t, e.hi, e.lo, e.ms, e.volume);
            else if (e.type == SIM_MIDI)
                notes += (e.msg[0] & 0xf0) == 0x90 && e.msg[2];
            else if (e.type == SIM_MIDI_RESET)
                printf("%8.3f tune ends, %d notes\n", t, notes), notes = 0;
            else if (e.type == SIM_SMS_SENT)
                printf("%8.3f message to %s: %s\n", t, m->hle->sms_to, m->hle->sms_text);
            else if (e.type == SIM_CALL)
                printf("%8.3f call state %d, number %s\n", t, e.state, m->hle->number);
        }
        int l = hle_lights(m);
        if (l != lights && m->cpu.insns > 80000000) {
            printf("%8.3f lights:%s%s%s%s\n", (double)m->cpu.cycles / CPU_HZ, l & LIGHT_KEYS ? " keys" : "",
                   l & LIGHT_LCD ? " lcd" : "", l & VIBRATING ? " vibrator" : "",
                   l & LIGHT_RHYTHM ? " (rhythm)" : "");
            lights = l;
        }
    }
}
static void shot(msm *m, const char *name) {
    FILE *f = fopen(name, "wb");
    if (!f)
        return;
    fprintf(f, "P6 128 128 255\n");
    for (int i = 0; i < 128 * 128; i++) {
        u16 v = m->lcd.fb[(i >> 7) * 132 + (i & 127)];
        fputc((v >> 11) * 255 / 31, f);
        fputc((v >> 5 & 63) * 255 / 63, f);
        fputc((v & 31) * 255 / 31, f);
    }
    fclose(f);
}
int main(int c, char **v) {
    msm *m = msm_new();
    if (c < 2 || !msm_load(m, v[1])) {
        puts("usage: scenario RD534F11.bin STEP...");
        return 1;
    }
    msm_reset(m);
    if (!hle_attach(m)) {
        puts("unknown firmware: no simulation");
        return 1;
    }
    hle_set_clock(m, 2026, 12, 15, 18, 30, 0);
    msm_power_key(m, true);
    run(m, 40000000);
    msm_power_key(m, false);
    run(m, 80000000);
    for (int i = 2; i < c; i++) {
        char *a = strchr(v[i], ':');
        if (!a) {
            run(m, strtoull(v[i], 0, 0) * 1000000);
            continue;
        }
        *a++ = 0;
        int n = atoi(a), key = (int)strtol(a, 0, 16);
        bool ok = true;
        sim_settings *s = &m->hle->set;
        if (!strcmp(v[i], "key")) {
            msm_key(m, key, true);
            run(m, 3000000);
            msm_key(m, key, false);
            run(m, 4000000);
        } else if (!strcmp(v[i], "hold"))
            msm_key(m, key, true);
        else if (!strcmp(v[i], "free"))
            msm_key(m, key, false);
        else if (!strcmp(v[i], "shot"))
            shot(m, a);
        else if (!strcmp(v[i], "bars"))
            s->service = n >= 0, s->bars = n < 0 ? 0 : n;
        else if (!strcmp(v[i], "bat"))
            s->battery = n;
        else if (!strcmp(v[i], "chg"))
            s->charger = n;
        else if (!strcmp(v[i], "drain"))
            s->drain = n;
        else if (!strcmp(v[i], "answer"))
            s->answer = n;
        else if (!strcmp(v[i], "ring"))
            ok = hle_call_in(m, a);
        else if (!strcmp(v[i], "hangup"))
            ok = hle_hang_up(m);
        else if (!strcmp(v[i], "sms"))
            ok = hle_sms_in(m, "9876543210", a);
        else if (!strcmp(v[i], "cycle")) {
            msm_power_cycle(m);
            msm_power_key(m, true);
            run(m, 40000000);
            msm_power_key(m, false);
        } else
            ok = false;
        if (!ok)
            printf("%8.3f step %s:%s refused\n", (double)m->cpu.cycles / CPU_HZ, v[i], a);
    }
    printf("%s, battery %.2f%%, stopped at pc=%x\n", msm_powered(m) ? "powered" : "powered off",
           m->hle->set.battery, m->cpu.r[15]);
    return 0;
}
