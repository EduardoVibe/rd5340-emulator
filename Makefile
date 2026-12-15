# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 EduardoVibe
CC?=gcc
CFLAGS?=-O2 -Wall -Wno-misleading-indentation
CORE=src/hle.c src/midi.c src/msm6025.c src/arm7.c
HEADERS=src/hle.h src/midi.h src/msm6025.h src/arm7.h

rd5340: src/main.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ src/main.c $(CORE) -lm

# make tests: scenario, monkey and the two libraries used by the Python checks
tests: scenario monkey cpulib.so libmidi.so
scenario: tests/scenario.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ tests/scenario.c $(CORE) -lm
monkey: tests/monkey.c $(CORE) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ tests/monkey.c $(CORE) -lm
cpulib.so: tests/cpulib.c src/arm7.c src/arm7.h
	$(CC) -O2 -shared -fPIC -o $@ tests/cpulib.c src/arm7.c
libmidi.so: src/midi.c src/midi.h
	$(CC) -O2 -shared -fPIC -o $@ src/midi.c
.PHONY: tests
