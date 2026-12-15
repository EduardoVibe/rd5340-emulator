/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* WebAssembly interface */
#include "hle.h"
#include <stdlib.h>
#include <string.h>
#define X(n) __attribute__((export_name(n)))
static msm *m;
static u32 rgba[128 * 128];
static char input[2][512]; /* number and text written by the page */
static struct {            /* last event, read by the page as eight 32-bit words */
    int type;
    u32 late_us, hi, lo, ms, volume, msg;
    int state;
} event;

X("init") u8 *w_init(void) {
    if (!m)
        m = msm_new();
    return m->flash;
}
/* Call once after copying an image to the address returned by init(). 1 = simulation available */
X("load") int w_load(u32 n) {
    m->flash_img = n;
    return hle_attach(m);
}
X("power_on") void w_power_on(void) { msm_power_cycle(m); }
X("run") u32 w_run(u32 n) {
    msm_run(m, n);
    u32 p = m->cpu.r[15];
    return p >= FLASH_SIZE && p - RAM_BASE >= RAM_SIZE;
}
X("cycles") double w_cyc(void) { return (double)m->cpu.cycles; }
X("key") void w_key(int c, int d) { msm_key(m, c, d != 0); }
X("power_key") void w_power_key(int d) { msm_power_key(m, d != 0); }
X("powered") int w_powered(void) { return msm_powered(m); }
X("lcd") u32 *w_lcd(void) {
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            u16 v = m->lcd.fb[y * 132 + x];
            u32 r = (v >> 11) * 255 / 31, g = ((v >> 5) & 63) * 255 / 63, b = (v & 31) * 255 / 31;
            rgba[y * 128 + x] = 0xff000000u | (b << 16) | (g << 8) | r;
        }
    return rgba;
}

/* Simulation. The page must not call these when load() returned 0. */
X("lights") int w_lights(void) { return hle_lights(m); }
X("call_state") int w_call_state(void) { return hle_call_state(m); }
X("input") char *w_input(int i) { return input[i & 1]; }
X("number") char *w_number(void) { return m->hle->number; }
X("sms_to") char *w_sms_to(void) { return m->hle->sms_to; }
X("sms_text") char *w_sms_text(void) { return m->hle->sms_text; }
X("call_in") int w_call_in(void) { return hle_call_in(m, input[0]); }
X("hang_up") int w_hang_up(void) { return hle_hang_up(m); }
X("sms_in") int w_sms_in(void) { return hle_sms_in(m, input[0], input[1]); }
X("set_clock") void w_clock(int y, int mo, int d, int h, int mi, int s) {
    hle_set_clock(m, y, mo, d, h, mi, s);
}
X("battery") double w_battery(void) { return m->hle->set.battery; }
X("set_battery") void w_set_battery(double v) { m->hle->set.battery = v; }
X("set_drain") void w_set_drain(double v) { m->hle->set.drain = v; }
X("set_charger") void w_set_charger(int v) { m->hle->set.charger = v; }
X("set_network") void w_set_network(int service, int bars) {
    m->hle->set.service = service;
    m->hle->set.bars = bars;
}
X("set_answer") void w_set_answer(int v) { m->hle->set.answer = v; }
X("poll") void *w_poll(void) {
    sim_event e;
    if (!hle_poll(m, &e))
        return NULL;
    event.type = e.type;
    event.late_us = e.time < m->cpu.cycles ? (u32)((m->cpu.cycles - e.time) * 1000000 / CPU_HZ) : 0;
    event.hi = e.hi;
    event.lo = e.lo;
    event.ms = e.ms;
    event.volume = e.volume;
    event.msg = e.msg[0] | (u32)e.msg[1] << 8 | (u32)e.msg[2] << 16;
    event.state = e.state;
    return &event;
}
