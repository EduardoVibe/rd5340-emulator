/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* Phone simulation layer
 *
 * The MSM6025 has parts that this emulator does not model: the audio DSP, the CDMA modem, the
 * battery and its charger. This layer replaces them at the point where the firmware talks to them.
 * It watches a few firmware functions, answers in place of the missing hardware and calls firmware
 * functions from the idle task to deliver events such as an incoming call.
 *
 * All addresses belong to one firmware build, so hle_attach() checks the image first. */
#ifndef HLE_H
#define HLE_H
#include "midi.h"
#include "msm6025.h"

#define HLE_SPAN 0x400000u /* hooks live in the first 4 MB of flash */
#define HLE_TRAP 0x7ffff0u /* return address used for injected calls */

enum { SIM_TONE = 1, SIM_TONE_STOP, SIM_MIDI, SIM_MIDI_RESET, SIM_SMS_SENT, SIM_CALL };
enum { CALL_IDLE, CALL_DIALING, CALL_RINGING, CALL_ACTIVE };
enum { ANSWER_YES, ANSWER_NEVER, ANSWER_BUSY }; /* what happens when the phone dials out */
enum { LIGHT_KEYS = 1, LIGHT_LCD = 2, VIBRATING = 4, LIGHT_RHYTHM = 8 };

typedef struct {
    int type;
    u64 time;   /* in CPU cycles */
    u32 hi, lo; /* SIM_TONE: frequencies in Hz */
    u32 ms;     /* SIM_TONE: duration */
    u32 volume; /* SIM_TONE: 0-100 */
    u8 msg[3];  /* SIM_MIDI: channel message */
    int state;  /* SIM_CALL: new CALL_ state */
} sim_event;

/* Settings. They survive power cycles; front ends may change them at any time. */
typedef struct {
    bool service;
    int bars;       /* 0-5 */
    double battery; /* percent */
    double drain;   /* time multiplier for battery use, 0 = frozen */
    bool charger;
    int answer; /* ANSWER_ value */
} sim_settings;

typedef struct {
    bool report; /* true: modem report, false: plain function call */
    u32 fn, arg[4];
    u16 cmd;
    u8 data[76];
} hle_job;

typedef struct hle {
    sim_settings set;
    sim_event ev[1024];
    u32 ev_head, ev_tail;
    char number[33];                /* other party of the current call */
    char sms_to[33], sms_text[256]; /* last message sent by the phone */
    u64 local_ms;                   /* clock to load into the phone, 0 = leave alone */
    /* everything from here on is cleared at power on */
    bool ready, skip;
    hle_job job[16];
    int job_head, jobs, stage;
    int sent_service;
    int call;
    u64 connect_at, ringback_at, give_up_at;
    u64 last_tick;
    midi_event tune[12000];
    int tune_len, tune_pos;
    u32 tune_us;
    u64 tune_start;
    u32 last_beat_us;
    u32 tune_obj; /* firmware player that owns the tune */
    u64 rhythm_until;
    u32 last_tone;
    u64 last_tone_at;
    int scratch, sms_id;
    u8 map[HLE_SPAN >> 1];
} hle;

/* Returns false, and leaves the phone without simulation, when the firmware is not the known one. */
bool hle_attach(msm *m);
void hle_reset(msm *m);
void hle_hook(msm *m);
void hle_tick(msm *m);

bool hle_poll(msm *m, sim_event *e);
void hle_set_clock(msm *m, int year, int month, int day, int hour, int min, int sec);
int hle_lights(const msm *m);
int hle_call_state(const msm *m);
/* These return false when the phone cannot take the event right now. */
bool hle_call_in(msm *m, const char *number);
bool hle_hang_up(msm *m); /* the other party hangs up */
bool hle_sms_in(msm *m, const char *from, const char *text);

static inline void hle_check(msm *m) {
    u32 pc = m->cpu.r[15];
    if (pc < HLE_SPAN ? m->hle->map[pc >> 1] : pc == HLE_TRAP)
        hle_hook(m);
}
#endif
