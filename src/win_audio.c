/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
#include "win_audio.h"
#include <windows.h>
#include <mmsystem.h>
#include <math.h>

/* The emulator runs in bursts of a few milliseconds, so events arrive in clumps. Each one carries its
 * emulated time and is played LATENCY seconds after it, which restores the original spacing. */
#define LATENCY 0.040
#define RATE 22050
#define BLOCK 176 /* 8 ms */
#define BLOCKS 6
#define QUEUE 4096

typedef struct {
    double due;
    sim_event e;
} item;

static item queue[QUEUE];
static unsigned head, tail;
static CRITICAL_SECTION lock;
static HANDLE thread, wake;
static volatile LONG quit;
static volatile LONG volume = 70;
static HWAVEOUT wave;
static HMIDIOUT synth;
static WAVEHDR block[BLOCKS];
static short samples[BLOCKS][BLOCK];
static struct {
    double phase_hi, phase_lo, step_hi, step_lo;
    double level, target; /* ramped, so that tones start and end without a click */
    int left;
} tone;

static double seconds(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

static void set_synth_volume(void) {
    DWORD v = (DWORD)volume * 0xffff / 100;
    if (synth)
        midiOutSetVolume(synth, v << 16 | v);
}

static void play(const sim_event *e) {
    switch (e->type) {
    case SIM_TONE:
        tone.step_hi = 6.283185307 * e->hi / RATE;
        tone.step_lo = 6.283185307 * e->lo / RATE;
        tone.target = e->volume / 100.0;
        tone.left = (int)(e->ms * RATE / 1000);
        break;
    case SIM_TONE_STOP: tone.left = 0; break;
    case SIM_MIDI:
        if (synth)
            midiOutShortMsg(synth, e->msg[0] | (DWORD)e->msg[1] << 8 | (DWORD)e->msg[2] << 16);
        break;
    case SIM_MIDI_RESET:
        if (synth)
            midiOutReset(synth);
        break;
    }
}

static void fill(short *s) {
    double gain = volume / 100.0 * 0.22 * 32767;
    for (int i = 0; i < BLOCK; i++) {
        double want = tone.left > 0 ? tone.target : 0;
        if (tone.left > 0)
            tone.left--;
        tone.level += (want - tone.level) * 0.03;
        s[i] = (short)((sin(tone.phase_hi) + sin(tone.phase_lo)) * tone.level * gain);
        tone.phase_hi = fmod(tone.phase_hi + tone.step_hi, 6.283185307);
        tone.phase_lo = fmod(tone.phase_lo + tone.step_lo, 6.283185307);
    }
}

static DWORD WINAPI run(void *unused) {
    (void)unused;
    while (!quit) {
        for (;;) {
            item it;
            bool ready = false;
            EnterCriticalSection(&lock);
            if (head != tail && queue[tail % QUEUE].due <= seconds()) {
                it = queue[tail++ % QUEUE];
                ready = true;
            }
            LeaveCriticalSection(&lock);
            if (!ready)
                break;
            play(&it.e);
        }
        if (wave)
            for (int i = 0; i < BLOCKS; i++)
                if (!(block[i].dwFlags & WHDR_INQUEUE)) {
                    fill(samples[i]);
                    waveOutWrite(wave, &block[i], sizeof block[i]);
                }
        WaitForSingleObject(wake, 2);
    }
    return 0;
}

int audio_open(void) {
    int found = 0;
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 1, RATE, RATE * 2, 2, 16, 0};
    timeBeginPeriod(1);
    InitializeCriticalSection(&lock);
    wake = CreateEventW(0, FALSE, FALSE, 0);
    if (waveOutOpen(&wave, WAVE_MAPPER, &f, (DWORD_PTR)wake, 0, CALLBACK_EVENT) == MMSYSERR_NOERROR) {
        found |= AUDIO_WAVE;
        for (int i = 0; i < BLOCKS; i++) {
            block[i].lpData = (LPSTR)samples[i];
            block[i].dwBufferLength = sizeof samples[i];
            waveOutPrepareHeader(wave, &block[i], sizeof block[i]);
        }
    } else
        wave = 0;
    if (midiOutOpen(&synth, MIDI_MAPPER, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
        found |= AUDIO_MIDI;
        set_synth_volume();
    } else
        synth = 0;
    thread = CreateThread(0, 0, run, 0, 0, 0);
    SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
    return found;
}

void audio_event(const sim_event *e, u64 now) {
    if (!thread || e->type > SIM_MIDI_RESET)
        return;
    double age = e->time < now ? (double)(now - e->time) / CPU_HZ : 0;
    EnterCriticalSection(&lock);
    if (head - tail < QUEUE) {
        item *it = &queue[head++ % QUEUE];
        it->e = *e;
        it->due = seconds() + LATENCY - (age < LATENCY ? age : LATENCY);
    }
    LeaveCriticalSection(&lock);
}

void audio_volume(int percent) {
    volume = percent;
    set_synth_volume();
}

void audio_silence(void) {
    sim_event e = {0};
    e.type = SIM_TONE_STOP;
    audio_event(&e, 0);
    e.type = SIM_MIDI_RESET;
    audio_event(&e, 0);
}

void audio_close(void) {
    if (!thread)
        return;
    quit = 1;
    SetEvent(wake);
    WaitForSingleObject(thread, 1000);
    CloseHandle(thread);
    thread = 0;
    if (synth) {
        midiOutReset(synth);
        midiOutClose(synth);
    }
    if (wave) {
        waveOutReset(wave);
        for (int i = 0; i < BLOCKS; i++)
            waveOutUnprepareHeader(wave, &block[i], sizeof block[i]);
        waveOutClose(wave);
    }
    timeEndPeriod(1);
}
