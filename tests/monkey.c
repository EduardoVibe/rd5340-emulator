/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* Presses random keys and throws random calls, messages, signal and battery changes at the phone.
 * usage: monkey RD534F11.bin SEED KEYS */
#include "../src/hle.h"
#include <stdio.h>
#include <stdlib.h>
static int count[8];
static void random_event(msm *m) {
    sim_settings *s = &m->hle->set;
    switch (rand() % 8) {
    case 0: count[0] += hle_call_in(m, rand() % 4 ? "5551234567" : ""); break;
    case 1: count[1] += hle_hang_up(m); break;
    case 2: count[2] += hle_sms_in(m, "5557654321", "Monkey test message, number 1234567890"); break;
    case 3: s->service = rand() % 4 != 0; break;
    case 4: s->bars = rand() % 6; break;
    case 5: s->battery = 8 + rand() % 92; break;
    case 6: s->charger = rand() & 1; break;
    case 7: s->answer = rand() % 3; break;
    }
}
int main(int c, char **v) {
    msm *m = msm_new();
    if (c < 4 || !msm_load(m, v[1]))
        return 1;
    srand((unsigned)atoi(v[2]));
    msm_reset(m);
    if (!hle_attach(m))
        puts("unknown firmware: running without the simulation layer");
    msm_power_key(m, true);
    msm_run(m, 40000000);
    msm_power_key(m, false);
    msm_run(m, 80000000);
    static const int K[] = {9,   9,   9,   10,  0x8d, 0x8e, 0x8e, 0x8f, 0x90, 0x90, 0x52, 0x52, 0x95, 0x50,
                            '1', '2', '3', '4', '5',  '6',  '7',  '8',  '9',  '0',  0x2a, 0x23, 0x51};
    int n = atoi(v[3]);
    for (int i = 0; i < n; i++) {
        int k = K[rand() % 27];
        if (m->hle && !(rand() % 4))
            random_event(m);
        msm_key(m, k, true);
        msm_run(m, 2500000);
        msm_key(m, k, false);
        for (int j = 0; j < 40; j++) {
            msm_run(m, 100000);
            sim_event e;
            while (hle_poll(m, &e))
                count[3] += e.type == SIM_TONE, count[4] += e.type == SIM_MIDI_RESET,
                    count[5] += e.type == SIM_SMS_SENT,
                    count[6] += e.type == SIM_CALL && e.state == CALL_DIALING;
            u32 p = m->cpu.r[15];
            if (p >= 0x86630 && p < 0x86640) {
                printf("seed %s: FATAL ERROR at key %d\n", v[2], i);
                return 2;
            }
            if ((p >= 0x400000 && p - RAM_BASE >= RAM_SIZE && p != HLE_TRAP) || p == 0x9579c) {
                printf("seed %s: STOPPED at key %d pc=%x\n", v[2], i, p);
                return 2;
            }
            if (!msm_powered(m)) {
                msm_power_cycle(m);
                msm_power_key(m, true);
                msm_run(m, 40000000);
                msm_power_key(m, false);
                msm_run(m, 80000000);
                count[7]++;
            }
        }
    }
    printf(
        "seed %s: %d keys, ok. calls in %d, out %d, hung up %d, messages in %d, out %d, tones %d, tunes %d, "
        "restarts %d, unmapped accesses %u\n",
        v[2], n, count[0], count[6], count[1], count[2], count[5], count[3], count[4], count[7], m->unmapped);
    return 0;
}
