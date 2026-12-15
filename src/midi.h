/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* Standard MIDI File reader: turns a tune into a flat, time-ordered event list */
#ifndef MIDI_H
#define MIDI_H
#include "arm7.h"
typedef struct {
    u32 us;    /* time from the start of the tune, in microseconds */
    u8 msg[3]; /* channel message, ready for a synthesiser */
    u8 track;
} midi_event;
/* Returns the number of events (0 if the data is not a usable MIDI file). */
int midi_parse(const u8 *data, u32 size, midi_event *out, int max, u32 *length_us);
#endif
