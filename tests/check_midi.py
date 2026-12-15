# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 EduardoVibe
"""Compares the MIDI reader with the mido library on every tune found in a firmware image.
usage: check_midi.py libmidi.so RD534F11.bin      (pip install mido) """
import ctypes, io, struct, sys
import mido

class Event(ctypes.Structure):
    _fields_ = [("us", ctypes.c_uint32), ("msg", ctypes.c_uint8 * 3), ("track", ctypes.c_uint8)]

lib = ctypes.CDLL(sys.argv[1])
data = open(sys.argv[2], "rb").read()[:0x400000]
buf = (Event * 12000)()
files = events = skipped = worst = 0
pos = data.find(b"MThd")
while pos >= 0:
    tracks = struct.unpack_from(">H", data, pos + 10)[0]
    end = pos + 14
    while tracks and data[end:end + 4] == b"MTrk":
        end += 8 + struct.unpack_from(">I", data, end + 4)[0]
        tracks -= 1
    tune = data[pos:end]
    try:
        ref, t = [], 0.0
        for m in mido.MidiFile(file=io.BytesIO(tune)):
            t += m.time
            if not m.is_meta and m.type != "sysex":
                ref.append((t, bytes(m.bytes())))
    except Exception as e:
        ref = None
    if ref:
        length = ctypes.c_uint32()
        n = lib.midi_parse(tune, len(tune), buf, 12000, ctypes.byref(length))
        assert n == len(ref), (hex(pos), n, len(ref))
        # same instant, any order: both readers merge the tracks their own way
        key = lambda e: (round(e[0] * 1000), e[1])
        mine = sorted((e.us / 1e6, bytes(e.msg)[:2 if e.msg[0] & 0xE0 == 0xC0 else 3]) for e in buf[:n])
        for a, b in zip(sorted(mine, key=lambda e: (e[1], e[0])), sorted(ref, key=lambda e: (e[1], e[0]))):
            assert a[1] == b[1] and abs(a[0] - b[0]) < 0.001, (hex(pos), a, b)
            worst = max(worst, abs(a[0] - b[0]))
        files += 1
        events += n
    else:
        skipped += 1
    pos = data.find(b"MThd", pos + 4)
print(f"{files} tunes, {events} events identical, worst timing error {worst * 1e6:.0f} us, {skipped} not valid MIDI")
