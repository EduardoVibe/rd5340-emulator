/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "hle.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* ---- Firmware addresses (RD534F11) ---- */
enum {
    /* watched functions */
    FW_IDLE_LOOP = 0x0c3248,  /* top of the idle task loop: interrupts on, r0-r3 free */
    FW_TONE = 0x01524e,       /* (high Hz, low Hz, volume, ms); 0 Hz stops */
    FW_RING_TONE = 0x00bbf0,  /* same arguments */
    FW_MIDI_START = 0x0ea552, /* (player, ?, data) */
    FW_MIDI_STOP = 0x0ec592,  /* (player, reason) */
    FW_VOCODER = 0x01740e,    /* returns the state of the audio DSP, 2 = awake */
    FW_BATTERY = 0x0e86a8,    /* returns the battery voltage, 0-255 */
    FW_CHARGING = 0x01846c,
    FW_CHARGER_PRESENT = 0x0181da,
    FW_RSSI = 0x01ecd4,          /* returns the signal strength in -dBm */
    FW_MODEM_COMMAND = 0x030ffa, /* (command buffer) */
    FW_MODEM_OFFLINE = 0x01f892,
    FW_MODEM_HAS_SERVICE = 0x01f092,
    /* called functions */
    FW_REPORT_ALLOC = 0x01a80e,
    FW_REPORT_POST = 0x01b0c8,
    FW_QUEUE_PUT = 0x0239ae,  /* (queue, item) */
    FW_DATA_BURST = 0x01b7a0, /* (type, 0, data, length) */
    FW_BEAT = 0x012a7c,       /* melody beat: toggles the key lights and the vibrator */
    /* variables */
    RAM_CLOCK_MS = 0x14039c50,
    RAM_NOT_ACTIVATED = 0x140f4938, /* set when the phone number starts with 000000 */
    RAM_CALL_STATE = 0x1403aa1d,
    RAM_REPORT_QUEUE = 0x1403a7d4,
    RAM_BEAT_ARG = 0x14025c50,
};

/* Modem commands and reports, by their firmware numbers */
enum { MC_DIAL = 1, MC_ANSWER = 2, MC_END = 4, MC_SEND_SMS = 9, MC_ACQUIRE = 0x0b };
enum {
    RPT_PAGE = 4,
    RPT_RELEASE = 0x0c,
    RPT_CONNECTED = 0x0f,
    RPT_CALLER_ID = 0x12,
    RPT_SMS_DONE = 0x22,
    RPT_SERVICE = 0x104,
    RPT_ACQUIRED = 0x106
};

#define SCRATCH 0x01000000u /* unused flash window: buffers read by the firmware */
#define SECONDS(s) ((u64)((s) * (double)CPU_HZ))
#define IMAGE_SIZE 0x200000u

/* ---- Phone memory ---- */
static u8 get8(const msm *m, u32 a) {
    if (a - RAM_BASE < RAM_SIZE)
        return m->ram[a - RAM_BASE];
    return a < FLASH_SIZE ? m->flash[a] : 0;
}
static u32 get16(const msm *m, u32 a) { return get8(m, a) | (u32)get8(m, a + 1) << 8; }
static u32 get32(const msm *m, u32 a) { return get16(m, a) | get16(m, a + 2) << 16; }
static void put(msm *m, u32 a, const void *d, u32 n) {
    if (a - RAM_BASE <= RAM_SIZE - n)
        memcpy(m->ram + (a - RAM_BASE), d, n);
}
static void put32(msm *m, u32 a, u32 v) { put(m, a, &v, 4); }
static void put16(msm *m, u32 a, u16 v) { put(m, a, &v, 2); }

/* ---- Events for the front end ---- */
static sim_event *emit(msm *m, int type, u64 time) {
    hle *h = m->hle;
    sim_event *e = &h->ev[h->ev_head++ % 1024];
    if (h->ev_head - h->ev_tail > 1024)
        h->ev_tail = h->ev_head - 1024; /* nobody is listening: drop the oldest */
    memset(e, 0, sizeof *e);
    e->type = type;
    e->time = time;
    return e;
}
bool hle_poll(msm *m, sim_event *e) {
    hle *h = m->hle;
    if (!h || h->ev_head == h->ev_tail)
        return false;
    *e = h->ev[h->ev_tail++ % 1024];
    return true;
}

/* ---- Calling into the firmware ---- */
static hle_job *add_job(msm *m) {
    hle *h = m->hle;
    if (h->jobs == 16)
        return NULL;
    hle_job *j = &h->job[(h->job_head + h->jobs++) & 15];
    memset(j, 0, sizeof *j);
    return j;
}
static void call_firmware(msm *m, u32 fn, u32 a, u32 b, u32 c, u32 d) {
    hle_job *j = add_job(m);
    if (j) {
        j->fn = fn;
        j->arg[0] = a;
        j->arg[1] = b;
        j->arg[2] = c;
        j->arg[3] = d;
    }
}
static void report(msm *m, int cmd, const void *data, int n) {
    hle_job *j = add_job(m);
    if (j) {
        j->report = true;
        j->cmd = (u16)cmd;
        memcpy(j->data, data, (size_t)n);
    }
}
static void return_value(msm *m, u32 v) {
    m->cpu.r[0] = v;
    m->cpu.r[15] = m->cpu.r[14] & ~1u;
}
static void jump(msm *m, u32 fn) {
    m->cpu.r[14] = HLE_TRAP | 1;
    m->cpu.r[15] = fn;
}

/* The idle loop keeps nothing in r0-r3 at its first instruction, so a call made there needs no
 * saved state. A modem report takes two calls: get a buffer, then post it. */
static void run_jobs(msm *m, bool returned) {
    hle *h = m->hle;
    u32 *r = m->cpu.r;
    hle_job *j = &h->job[h->job_head];
    if (returned && h->stage == 1) {
        u32 b = r[0];
        put16(m, b + 4, j->cmd);
        put32(m, b + 8, 0);
        put32(m, b + 0x14, RAM_REPORT_QUEUE);
        put(m, b + 0x18, j->data, sizeof j->data);
        h->stage = 2;
        jump(m, FW_REPORT_POST);
        return;
    }
    if (returned) {
        h->job_head = (h->job_head + 1) & 15;
        h->jobs--;
        h->stage = 0;
        r[15] = FW_IDLE_LOOP;
        h->skip = true; /* let the loop run once between jobs */
        return;
    }
    if (!h->jobs || h->stage)
        return;
    if (j->report) {
        h->stage = 1;
        jump(m, FW_REPORT_ALLOC);
    } else {
        h->stage = 2;
        memcpy(r, j->arg, sizeof j->arg);
        jump(m, j->fn);
    }
}

/* ---- Clock ---- */
static u32 days_before(int y, int mo) { /* days from 6 Jan 1980 to the first day of the month */
    static const u16 cum[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int leaps = (y - 1) / 4 - (y - 1) / 100 + (y - 1) / 400 - (1979 / 4 - 1979 / 100 + 1979 / 400);
    bool leap = (!(y % 4) && y % 100) || !(y % 400);
    return (u32)((y - 1980) * 365 + leaps + cum[mo - 1] + (mo > 2 && leap)) - 5;
}
void hle_set_clock(msm *m, int y, int mo, int d, int hh, int mi, int s) {
    if (m->hle)
        m->hle->local_ms =
            ((days_before(y, mo) + (u32)d - 1) * 86400ull + (u32)(hh * 3600 + mi * 60 + s)) * 1000;
}
static void phone_time(const msm *m, int t[6]) {
    u32 s = (u32)((get32(m, RAM_CLOCK_MS) | (u64)get32(m, RAM_CLOCK_MS + 4) << 32) / 1000);
    u32 day = s / 86400;
    int y = 1980, mo = 1;
    while (days_before(y + 1, 1) <= day && y < 2099)
        y++;
    while (mo < 12 && days_before(y, mo + 1) <= day)
        mo++;
    t[0] = y;
    t[1] = mo;
    t[2] = (int)(day - days_before(y, mo)) + 1;
    t[3] = (int)(s / 3600 % 24);
    t[4] = (int)(s / 60 % 60);
    t[5] = (int)(s % 60);
}

/* ---- Text messages (IS-637) ---- */
typedef struct {
    u8 *p;
    int bits;
} bit_writer;
static void put_bits(bit_writer *w, u32 v, int n) {
    while (n--) {
        if (!(w->bits & 7))
            w->p[w->bits >> 3] = 0;
        if (v >> n & 1)
            w->p[w->bits >> 3] |= (u8)(0x80 >> (w->bits & 7));
        w->bits++;
    }
}
static int bytes(const bit_writer *w) { return (w->bits + 7) >> 3; }

static void data_burst(msm *m, const u8 *d, int n) {
    u32 a = SCRATCH + (u32)(m->hle->scratch++ & 7) * 512;
    memcpy(m->flash + a, d, (size_t)n);
    call_firmware(m, FW_DATA_BURST, 3, 0, a, (u32)n);
}
static int digits_only(const char *s, char *out) {
    int n = 0;
    for (; *s && n < 32; s++)
        if ((*s >= '0' && *s <= '9') || *s == '*' || *s == '#')
            out[n++] = *s;
    out[n] = 0;
    return n;
}
bool hle_sms_in(msm *m, const char *from, const char *text) {
    hle *h = m->hle;
    char num[33];
    int nd = digits_only(from, num), len = (int)strlen(text), n = 0, t[6];
    if (!h || !h->ready || !h->set.service || h->jobs > 12 || !nd || !len)
        return false;
    if (len > 160)
        len = 160;
    u8 o[300];
    static const u8 header[] = {0, 0, 2, 0x10, 2}; /* point-to-point, teleservice 4098 */
    memcpy(o, header, sizeof header);
    n = sizeof header;
    bit_writer w = {o + n + 2, 0}; /* originating address */
    put_bits(&w, 0, 2);
    put_bits(&w, (u32)nd, 8);
    for (int i = 0; i < nd; i++)
        put_bits(&w,
                 num[i] == '0'   ? 10u
                 : num[i] == '*' ? 11u
                 : num[i] == '#' ? 12u
                                 : (u32)(num[i] - '0'),
                 4);
    o[n] = 2;
    o[n + 1] = (u8)bytes(&w);
    n += 2 + bytes(&w);
    int bearer = n; /* bearer data */
    o[n] = 8;
    n += 2;
    o[n++] = 0; /* message identifier: deliver */
    o[n++] = 3;
    w = (bit_writer){o + n, 0};
    put_bits(&w, 1, 4);
    put_bits(&w, (u32)++h->sms_id & 0xffff, 16);
    put_bits(&w, 0, 4);
    n += 3;
    w = (bit_writer){o + n + 2, 0}; /* user data: 7-bit ASCII */
    put_bits(&w, 2, 5);
    put_bits(&w, (u32)len, 8);
    for (int i = 0; i < len; i++) {
        u8 c = (u8)text[i];
        put_bits(&w, c >= 0x20 && c < 0x7f ? c : c == '\n' ? '\n' : '?', 7);
    }
    o[n] = 1;
    o[n + 1] = (u8)bytes(&w);
    n += 2 + bytes(&w);
    phone_time(m, t);
    t[0] %= 100;
    o[n++] = 3; /* time stamp, BCD */
    o[n++] = 6;
    for (int i = 0; i < 6; i++)
        o[n++] = (u8)(t[i] / 10 << 4 | t[i] % 10);
    o[bearer + 1] = (u8)(n - bearer - 2);
    data_burst(m, o, n);
    return true;
}

static u32 get_bits(const msm *m, u32 a, u32 *pos, int n) {
    u32 v = 0;
    while (n--) {
        v = v << 1 | (get8(m, a + (*pos >> 3)) >> (7 - (*pos & 7)) & 1);
        ++*pos;
    }
    return v;
}
static void decode_user_data(const msm *m, u32 a, u32 len, char *out, int max) {
    u32 pos = 0, enc = get_bits(m, a, &pos, 5);
    if (enc == 1)
        pos += 8;
    u32 count = get_bits(m, a, &pos, 8);
    int width = enc == 2 || enc == 3 ? 7 : enc == 4 ? 16 : 8, n = 0;
    while (count-- && pos + (u32)width <= len * 8 && n < max - 1) {
        u32 c = get_bits(m, a, &pos, width);
        out[n++] = (c >= 0x20 && c < 0x7f) || c == '\n' ? (char)c : '?';
    }
    out[n] = 0;
}
/* The phone sends a message: decode it, confirm it and acknowledge it. */
static void sms_out(msm *m, u32 p) {
    hle *h = m->hle;
    u32 len = get16(m, p + 2), a = p + 4;
    u8 ack[] = {2, 7, 1, 0}; /* transport layer acknowledge */
    h->sms_to[0] = h->sms_text[0] = 0;
    for (u32 i = 1; i + 2 <= len;) {
        u32 id = get8(m, a + i), n = get8(m, a + i + 1), v = a + i + 2;
        if (id == 4) { /* destination address */
            u32 pos = 0, digit8 = get_bits(m, v, &pos, 1);
            pos++;
            if (digit8)
                pos += 7;
            u32 nd = get_bits(m, v, &pos, 8);
            int k = 0;
            while (nd-- && k < 32)
                h->sms_to[k++] =
                    digit8 ? (char)get_bits(m, v, &pos, 8) : "?1234567890*#???"[get_bits(m, v, &pos, 4)];
            h->sms_to[k] = 0;
        } else if (id == 6) {
            ack[3] = get8(m, v) & 0xfc;
        } else if (id == 8) {
            for (u32 j = 0; j + 2 <= n;) {
                u32 sn = get8(m, v + j + 1);
                if (get8(m, v + j) == 1)
                    decode_user_data(m, v + j + 2, sn, h->sms_text, sizeof h->sms_text);
                j += 2 + sn;
            }
        }
        i += 2 + n;
    }
    static const u8 sent[] = {3, 0};
    report(m, RPT_SMS_DONE, sent, 2);
    data_burst(m, ack, 4);
    if (h->sms_text[0])
        emit(m, SIM_SMS_SENT, m->cpu.cycles);
}

/* ---- Calls ---- */
static void set_call(msm *m, int state) {
    hle *h = m->hle;
    if (state != CALL_DIALING && h->call == CALL_DIALING)
        emit(m, SIM_TONE_STOP, m->cpu.cycles);
    if (state != CALL_DIALING)
        h->connect_at = h->ringback_at = 0;
    if (h->call != state) {
        h->call = state;
        emit(m, SIM_CALL, m->cpu.cycles)->state = state;
    }
}
int hle_call_state(const msm *m) { return m->hle ? m->hle->call : CALL_IDLE; }

bool hle_call_in(msm *m, const char *number) {
    hle *h = m->hle;
    if (!h || !h->ready || !h->set.service || h->call != CALL_IDLE || get8(m, RAM_CALL_STATE) || h->jobs > 8)
        return false;
    static const u8 page[] = {3, 0, 0}; /* service option 3: EVRC voice */
    u8 id[76] = {1};
    int n = digits_only(number, h->number);
    id[8] = (u8)n;
    memcpy(id + 9, h->number, (size_t)n);
    report(m, RPT_PAGE, page, sizeof page);
    if (n)
        report(m, RPT_CALLER_ID, id, sizeof id);
    set_call(m, CALL_RINGING);
    h->give_up_at = m->cpu.cycles + SECONDS(40);
    return true;
}
bool hle_hang_up(msm *m) {
    hle *h = m->hle;
    if (!h || h->call == CALL_IDLE || h->jobs > 12)
        return false;
    static const u8 none[4] = {0};
    report(m, RPT_RELEASE, none, sizeof none);
    set_call(m, CALL_IDLE);
    return true;
}
static void connect_call(msm *m) {
    static const u8 connected[] = {3, 0};
    report(m, RPT_CONNECTED, connected, 2);
    set_call(m, CALL_ACTIVE);
}

/* Takes the place of the modem task. Returns false to let the original code see the command. */
static bool modem_command(msm *m, u32 buf) {
    hle *h = m->hle;
    u8 cmd = get8(m, buf + 0x10);
    static const u8 zero[4] = {0};
    if (cmd == 0 || (cmd >= 0x0d && cmd <= 0x10) || cmd == 0x15)
        return false; /* start-up and state commands */
    if (cmd == MC_ACQUIRE)
        report(m, RPT_ACQUIRED, zero, 1);
    else if (cmd == MC_DIAL) {
        int n = get8(m, buf + 0x1b);
        for (int i = 0; i < n && i < 32; i++)
            h->number[i] = (char)get8(m, buf + 0x1c + (u32)i);
        h->number[n < 32 ? n : 32] = 0;
        set_call(m, CALL_DIALING);
        h->ringback_at = m->cpu.cycles + SECONDS(1.5);
        h->connect_at = m->cpu.cycles + SECONDS(h->set.answer == ANSWER_BUSY ? 6.0 : 8.0);
    } else if (cmd == MC_ANSWER)
        connect_call(m);
    else if (cmd == MC_END)
        set_call(m, CALL_IDLE);
    else if (cmd == MC_SEND_SMS)
        sms_out(m, get32(m, buf + 0x18));
    return true;
}
static void run_call(msm *m, u64 now) {
    hle *h = m->hle;
    if (h->call == CALL_RINGING && now >= h->give_up_at)
        hle_hang_up(m);
    if (h->call != CALL_DIALING)
        return;
    if (h->connect_at && now >= h->connect_at) {
        h->connect_at = 0;
        if (h->set.answer == ANSWER_YES) {
            connect_call(m);
            return;
        }
        if (h->set.answer == ANSWER_BUSY) {
            hle_hang_up(m);
            return;
        }
    }
    if (h->ringback_at && now >= h->ringback_at) { /* on a real call the network sends these tones */
        bool busy = h->set.answer == ANSWER_BUSY;
        sim_event *e = emit(m, SIM_TONE, now);
        e->hi = busy ? 620 : 440;
        e->lo = 480;
        e->ms = busy ? 500 : 1000;
        e->volume = 35;
        h->ringback_at = now + SECONDS(busy ? 1 : 4);
    }
}

/* ---- Sound ---- */
static void tone(msm *m, u32 hi, u32 lo, int level, u32 ms) {
    hle *h = m->hle;
    if (!hi && !lo) {
        emit(m, SIM_TONE_STOP, m->cpu.cycles);
        return;
    }
    if (hi > 20000 || lo > 20000)
        return;
    /* While it waits for the audio DSP the firmware asks for the same tone several times. */
    u32 key = hi << 16 | lo;
    if (h->last_tone == key && m->cpu.cycles - h->last_tone_at < SECONDS(0.04))
        return;
    h->last_tone = key;
    h->last_tone_at = m->cpu.cycles;
    sim_event *e = emit(m, SIM_TONE, m->cpu.cycles);
    e->hi = hi;
    e->lo = lo;
    e->ms = ms < 10000 ? ms : 10000;
    /* The level is in 1/100 dB. The earpiece and the loudspeaker share the host's output, so the
     * range is squeezed to a third: -30 dB in a call must stay audible next to a key beep. */
    e->volume = level >= 0 ? 100 : (u32)(100 * pow(10, level / 6000.0));
}
static void tune_stop(msm *m) {
    if (m->hle->tune_len)
        emit(m, SIM_MIDI_RESET, m->cpu.cycles);
    m->hle->tune_len = 0;
}
static void tune_start(msm *m, u32 player, u32 data) {
    hle *h = m->hle;
    u32 size = get32(m, player + 8);
    const u8 *p = data < FLASH_SIZE ? m->flash + data : NULL;
    if (!p && data - RAM_BASE < RAM_SIZE)
        p = m->ram + (data - RAM_BASE);
    u32 room = data < FLASH_SIZE ? FLASH_SIZE - data : RAM_BASE + RAM_SIZE - data;
    if (!p || size > room || size > 0x40000 || size < 14 || memcmp(p, "MThd", 4))
        return; /* a second call for the same tune points past its header */
    tune_stop(m);
    h->tune_len = midi_parse(p, size, h->tune, (int)(sizeof h->tune / sizeof *h->tune), &h->tune_us);
    h->tune_pos = 0;
    h->tune_start = m->cpu.cycles;
    h->tune_obj = player;
    h->last_beat_us = 0;
}
/* Plays the tune in step with the emulated clock and beats the key lights on its notes. */
static void run_tune(msm *m, u64 now) {
    hle *h = m->hle;
    if (!h->tune_len)
        return;
    u32 us = (u32)((now - h->tune_start) * 1000000 / CPU_HZ);
    while (h->tune_pos < h->tune_len && h->tune[h->tune_pos].us <= us) {
        const midi_event *t = &h->tune[h->tune_pos++];
        sim_event *e = emit(m, SIM_MIDI, h->tune_start + (u64)t->us * CPU_HZ / 1000000);
        memcpy(e->msg, t->msg, 3);
        if ((t->msg[0] & 0xf0) == 0x90 && t->msg[2] &&
            (t->us >= h->last_beat_us + 100000 || !h->last_beat_us)) {
            h->last_beat_us = t->us ? t->us : 1;
            h->rhythm_until = now + SECONDS(1);
            if (h->jobs < 8)
                call_firmware(m, FW_BEAT, RAM_BEAT_ARG, 0, 0, 0);
        }
    }
    if (us > h->tune_us + 200000 && h->call == CALL_RINGING) { /* keep ringing until answered */
        h->tune_start = now;
        h->tune_pos = 0;
        h->last_beat_us = 0;
    } else if (us > h->tune_us + 200000 && h->jobs < 8) {
        tune_stop(m);
        call_firmware(m, FW_MIDI_STOP, h->tune_obj, 2, 0, 0); /* end of tune: the firmware may repeat it */
    }
}

/* ---- Battery ---- */
static u32 battery_reading(double percent) {
    /* Chosen from the firmware's own limits: on standby it switches off at 65, asks for a recharge
     * below 85 and shows one bar below 124. In a call it lasts until 35. */
    static const double at[][2] = {{0, 30}, {2, 67}, {10, 84}, {20, 92}, {40, 110}, {65, 126}, {100, 160}};
    for (int i = 1; i < 7; i++)
        if (percent <= at[i][0])
            return (u32)(at[i - 1][1] +
                         (percent - at[i - 1][0]) * (at[i][1] - at[i - 1][1]) / (at[i][0] - at[i - 1][0]));
    return 160;
}
static void run_battery(msm *m, double seconds) {
    sim_settings *s = &m->hle->set;
    int lights = hle_lights(m);
    double per_hour = 0.5; /* percent: 200 h on standby */
    if (m->hle->call >= CALL_DIALING)
        per_hour += 33; /* 3 h of talk */
    if (lights & LIGHT_LCD)
        per_hour += 8;
    if (lights & LIGHT_KEYS)
        per_hour += 4;
    if (lights & VIBRATING)
        per_hour += 8;
    if (s->charger)
        per_hour -= 50; /* full in 2 h */
    s->battery -= per_hour / 3600 * seconds * s->drain;
    if (s->battery < 0)
        s->battery = 0;
    if (s->battery > 100)
        s->battery = 100;
}

int hle_lights(const msm *m) {
    u32 out, keys, v = 0;
    memcpy(&out, m->hw9 + 8, 4);
    memcpy(&keys, m->hw3 + 0x6e8, 4);
    if (out & 4 && keys & 0x10)
        v |= LIGHT_KEYS;
    if (out & 0x2000)
        v |= LIGHT_LCD;
    if (m->sbi[0x38][0x4a] & 0xf8)
        v |= VIBRATING;
    if (m->hle && m->cpu.cycles < m->hle->rhythm_until)
        v |= LIGHT_RHYTHM;
    return (int)v;
}

/* ---- Hooks ---- */
static const u32 hooks[] = {FW_IDLE_LOOP,        FW_TONE,    FW_RING_TONE,     FW_MIDI_START,
                            FW_MIDI_STOP,        FW_VOCODER, FW_CHARGING,      FW_CHARGER_PRESENT,
                            FW_BATTERY,          FW_RSSI,    FW_MODEM_COMMAND, FW_MODEM_OFFLINE,
                            FW_MODEM_HAS_SERVICE};

void hle_hook(msm *m) {
    hle *h = m->hle;
    u32 *r = m->cpu.r;
    switch (r[15]) {
    case HLE_TRAP: run_jobs(m, true); return;
    case FW_IDLE_LOOP:
        if (h->skip)
            h->skip = false;
        else
            run_jobs(m, false);
        return;
    case FW_TONE:
    case FW_RING_TONE: tone(m, r[0], r[1], (int)r[2], r[3]); return;
    case FW_MIDI_START: tune_start(m, r[0], r[2]); return;
    case FW_MIDI_STOP:
        if (r[1] && h->tune_len)
            tune_stop(m);
        return;
    case FW_VOCODER: return_value(m, 2); return;
    case FW_BATTERY: return_value(m, battery_reading(h->set.battery)); return;
    case FW_CHARGING:
    case FW_CHARGER_PRESENT: return_value(m, h->set.charger); return;
    case FW_RSSI: {
        static const u8 dbm[] = {125, 105, 98, 90, 82, 70};
        if (h->set.service)
            return_value(m, dbm[h->set.bars < 0 ? 0 : h->set.bars > 5 ? 5 : h->set.bars]);
        return;
    }
    case FW_MODEM_COMMAND: {
        u32 buf = r[0];
        if (modem_command(m, buf)) { /* handled here: give the buffer back */
            r[0] = get32(m, buf + 0xc);
            r[1] = buf;
            r[15] = FW_QUEUE_PUT;
        }
        return;
    }
    case FW_MODEM_OFFLINE: return_value(m, 0); return; /* keeps the phone in online mode */
    case FW_MODEM_HAS_SERVICE:
        if (h->set.service)
            return_value(m, 1);
        return;
    }
}

/* Called every system tick (about 5 ms). */
void hle_tick(msm *m) {
    hle *h = m->hle;
    u64 now = m->cpu.cycles;
    run_battery(m, (double)(now - h->last_tick) / CPU_HZ);
    h->last_tick = now;
    msm_gpio_in(m, 2, 4, !h->set.charger);
    run_tune(m, now);
    run_call(m, now);
    if (!h->ready && now > SECONDS(5)) /* the modem task is up by now */
    {
        static const u8 no = 0;
        put(m, RAM_NOT_ACTIVATED, &no, 1); /* otherwise the firmware keeps no call history */
        h->ready = true;
    }
    if (h->ready && h->local_ms) {
        put(m, RAM_CLOCK_MS, &h->local_ms, 8);
        h->local_ms = 0;
    }
    if (h->ready && h->sent_service != h->set.service && h->jobs < 8) {
        u8 srv[8] = {0, 0, 1, 1, 1, 2, 0, 0}; /* in service, home system, CDMA */
        if (!h->set.service)
            srv[2] = 0;
        if (!h->set.service && h->call != CALL_IDLE)
            hle_hang_up(m);
        report(m, RPT_SERVICE, srv, sizeof srv);
        h->sent_service = h->set.service;
    }
}

void hle_reset(msm *m) {
    hle *h = m->hle;
    if (!h)
        return;
    size_t from = offsetof(hle, ready);
    memset((u8 *)h + from, 0, offsetof(hle, map) - from);
    h->sent_service = -1;
    emit(m, SIM_TONE_STOP, 0);
    emit(m, SIM_MIDI_RESET, 0);
}

bool hle_attach(msm *m) {
    u64 f = 0xcbf29ce484222325u; /* FNV-1a of the code; contacts and settings live further up */
    for (u32 i = 0; i < IMAGE_SIZE; i++)
        f = (f ^ m->flash[i]) * 0x100000001b3u;
    if (f != 0x7374261da91ca864u) {
        free(m->hle);
        m->hle = NULL;
        return false;
    }
    if (!m->hle) {
        hle *h = m->hle = calloc(1, sizeof *h);
        if (!h)
            return false;
        for (unsigned i = 0; i < sizeof hooks / sizeof *hooks; i++)
            h->map[hooks[i] >> 1] = 1;
        h->set = (sim_settings){.service = true, .bars = 4, .battery = 80, .drain = 1, .answer = ANSWER_YES};
    }
    hle_reset(m);
    return true;
}
