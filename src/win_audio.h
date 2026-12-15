/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* Sound output on Windows: ringtones go to the system MIDI synthesiser, beeps to the wave output */
#ifndef WIN_AUDIO_H
#define WIN_AUDIO_H
#include "hle.h"
enum { AUDIO_WAVE = 1, AUDIO_MIDI = 2 };
int audio_open(void);                          /* returns the AUDIO_ outputs that are available */
void audio_event(const sim_event *e, u64 now); /* now: current emulated time in cycles */
void audio_volume(int percent);
void audio_silence(void);
void audio_close(void);
#endif
