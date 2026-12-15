/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "midi.h"
#include <string.h>

#define MAX_TRACKS 32

typedef struct {
    const u8 *p, *end;
    u32 tick;
    u8 status;
    bool done;
} track;

static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return be16(p) << 16 | be16(p + 2); }

static u32 varlen(track *t) {
    u32 v = 0;
    for (int i = 0; i < 4 && t->p < t->end; i++) {
        u8 b = *t->p++;
        v = v << 7 | (b & 0x7f);
        if (!(b & 0x80))
            break;
    }
    return v;
}

/* Moves to the next event of the track, adding its delta time. */
static void advance(track *t) {
    if (t->p >= t->end)
        t->done = true;
    else
        t->tick += varlen(t);
}

int midi_parse(const u8 *data, u32 size, midi_event *out, int max, u32 *length_us) {
    track tr[MAX_TRACKS];
    int tracks = 0, n = 0;
    if (size < 14 || memcmp(data, "MThd", 4) || be32(data + 4) < 6 || be32(data + 4) > size - 8)
        return 0;
    u32 division = be16(data + 12);
    if (!division || division & 0x8000) /* SMPTE time is not used by phone ringtones */
        return 0;
    for (u32 pos = 8 + be32(data + 4); pos + 8 <= size && tracks < MAX_TRACKS;) {
        u32 len = be32(data + pos + 4);
        if (len > size - pos - 8)
            len = size - pos - 8;
        if (!memcmp(data + pos, "MTrk", 4)) {
            track *t = &tr[tracks++];
            memset(t, 0, sizeof *t);
            t->p = data + pos + 8;
            t->end = t->p + len;
            advance(t);
        }
        pos += 8 + len;
    }
    double us = 0, us_per_tick = 500000.0 / division;
    u32 now = 0;
    for (;;) {
        track *t = NULL;
        for (int i = 0; i < tracks; i++)
            if (!tr[i].done && (!t || tr[i].tick < t->tick))
                t = &tr[i];
        if (!t || us > 3.6e9) /* one hour is far beyond any ringtone */
            break;
        us += (t->tick - now) * us_per_tick;
        now = t->tick;
        if (t->p >= t->end) {
            t->done = true;
            continue;
        }
        u8 s = *t->p;
        if (s & 0x80)
            t->p++;
        else
            s = t->status;
        if (s == 0xff) {
            u8 type = t->p < t->end ? *t->p++ : 0x2f;
            u32 len = varlen(t);
            if (len > (u32)(t->end - t->p))
                len = (u32)(t->end - t->p);
            if (type == 0x51 && len == 3)
                us_per_tick = (be16(t->p) << 8 | t->p[2]) / (double)division;
            t->p += len;
            if (type == 0x2f) {
                t->done = true;
                continue;
            }
        } else if (s == 0xf0 || s == 0xf7) {
            u32 len = varlen(t);
            t->p += len > (u32)(t->end - t->p) ? (u32)(t->end - t->p) : len;
        } else if (s >= 0x80 && s < 0xf0) {
            int args = (s & 0xe0) == 0xc0 ? 1 : 2;
            t->status = s;
            if (t->end - t->p < args) {
                t->done = true;
                continue;
            }
            if (n < max) {
                midi_event *e = &out[n++];
                e->us = (u32)us;
                e->track = (u8)(t - tr);
                e->msg[0] = s;
                e->msg[1] = t->p[0] & 0x7f;
                e->msg[2] = args == 2 ? t->p[1] & 0x7f : 0;
            }
            t->p += args;
        } else {
            t->done = true; /* damaged track */
            continue;
        }
        advance(t);
    }
    if (length_us)
        *length_us = (u32)us;
    return n;
}
