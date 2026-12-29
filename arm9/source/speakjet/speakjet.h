/*
 * This file is part of the SpeakJet C-Library package.
 * see https://github.com/andrew-davie/SpeakJet
 *
 * Copyright (c) 2026 Andrew Davie
 * SPDX-License-Identifier: MIT
 */

/*
 * speakjet: an emulation of the SpeakJet speech and sound synthesizer used
 * in the AtariVox.
 *
 * Written by Claude, Anthropic's AI model, under the direction of Andrew
 * Davie. See "How it was made" in README.md.
 *
 * docs/technical-manual.md describes the SpeakJet as measured on two real
 * AtariVoxes; docs/design.md the model built from those measurements.
 *
 *   - sj_write_byte() takes the raw serial byte stream and frames the two
 *     byte commands itself
 *   - sj_get_controls()/sj_set_controls() for save states
 *   - sj_power_on() to return the whole chip, sound included, to its
 *     power-on state
 *
 * A chip is NOT safe to use from more than one thread at once: the caller
 * must serialise writes and renders. Different chips are independent; the
 * library has no global state.
 *
 * The library is plain C99 and needs only libm.
 */

#ifndef SPEAKJET_H
#define SPEAKJET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* library version */
#define SJ_VERSION_MAJOR 0
#define SJ_VERSION_MINOR 5
#define SJ_VERSION_PATCH 10
#define SJ_VERSION "0.5.10"

/* the default rate at which samples are produced (the fixed-point renderer
 * can override this through speakjetfp.h). the chip makes its own at about
 * 8kHz (the manual: "The frequency is produced at a rate of 8192 samples per
 * second"; measured, 8015 to 8040), but holds each until the next, which puts
 * images of the sound up to 20kHz and more; the output is at a rate that
 * carries them */
#define SJ_SAMPLE_RATE 48000

/* the size of the input buffer, in bytes, and the level above which the
 * Buffer Half Full status line is set. from the manual */
#define SJ_BUFFER_SIZE 64
#define SJ_BUFFER_HALF_FULL 32

typedef struct sj_chip sj_chip;

/* create a chip in its power-on state. returns NULL if out of memory */
sj_chip *sj_new(void);
void sj_free(sj_chip *sj);

/* return the chip to its power-on state: buffer emptied, controls at their
 * defaults and the synthesizer silent */
void sj_power_on(sj_chip *sj);

/* the number of bytes a command takes, including its data byte */
int sj_command_size(uint8_t code);

/* write a command to the input buffer. the data byte is used only by
 * commands that take one. returns false if the buffer is too full to take
 * the command, in which case it is lost */
bool sj_write(sj_chip *sj, uint8_t code, uint8_t data);

/* write one byte of the serial command stream. a command that takes a data
 * byte is held until its data byte arrives. returns false if a completed
 * command was lost to a full buffer */
bool sj_write_byte(sj_chip *sj, uint8_t byte);

/* the state of the Buffer Half Full status line: true when the buffer holds
 * more than SJ_BUFFER_HALF_FULL bytes */
bool sj_buffer_half_full(const sj_chip *sj);

/* the state of the Speaking status line, as of the last sj_render() */
bool sj_speaking(const sj_chip *sj);

/* bytes in the input buffer, including the command that is executing */
int sj_buffered(const sj_chip *sj);

/* reset the chip as though the reset line had been cycled: the buffer is
 * cleared and the controls return to their defaults. the sound already
 * playing is not cut short. a half received two byte command is dropped */
void sj_reset(sj_chip *sj);

/* Start the noise's random sequence and the tones' oscillator phases from
 * the given seed (any value; without it the chip starts from fixed ones).
 * The real chip's tones start wherever their free-running oscillators are and
 * its noise is a long sequence, so each play differs: several seeds are
 * several plays of the same sound, for scoring a fit on what it is on average
 * rather than on one lucky or unlucky play */
void sj_seed(sj_chip *sj, uint32_t seed);

/* the output stage (2026-11-13). SJ_OUTPUT_CLEAN (the default): the chip's 8026 Hz samples interpolated band-limited to
 * SJ_SAMPLE_RATE, then the AtariVox's measured in-band response - no clock images. SJ_OUTPUT_ATARIVOX: the samples held
 * as the AtariVox holds them (it has no reconstruction filter), so every tone carries its mirror images round 8 kHz, as
 * the real thing's speaker does; the output as the library made it before this. Clean adds 3 ms of latency (the
 * interpolator's window). Either way the synthesis is the same */
#define SJ_OUTPUT_CLEAN 0
#define SJ_OUTPUT_ATARIVOX 1
void sj_set_output(sj_chip *sj, int mode);
int sj_get_output(const sj_chip *sj);

/* fill buf with the next n samples of output, at SJ_SAMPLE_RATE, in the
 * range -1 to 1. returns true if the chip is producing sound */
bool sj_render(sj_chip *sj, float *buf, size_t n);

/* the mnemonic of an allophone (128 to 199) or sound effect (200 to 254),
 * e.g. "IY" or "M1". NULL for any other code */
const char *sj_sound_name(uint8_t code);

/* the controls and modifiers that apply to the sounds still to come. these
 * are what a save state needs to keep; sound already playing and the input
 * buffer are not part of it */
typedef struct sj_controls {
  uint8_t volume; /* 0 to 127 */
  uint8_t speed;  /* 0 to 127 */
  uint8_t pitch;  /* 0 to 255 */
  uint8_t bend;   /* 0 to 15 */

  /* repeat count for the next sound (0 or 1 for no repeat) */
  uint8_t repeat;

  /* modifiers for the next sound */
  bool fast, slow, stress, relax;

  /* a two byte command waiting for its data byte in sj_write_byte(), or -1 */
  int pending_code;
} sj_controls;

/* the defaults the chip starts with and returns to on reset */
#define SJ_DEFAULT_VOLUME 96
#define SJ_DEFAULT_SPEED 114
#define SJ_DEFAULT_PITCH 88 /* the manual's 88: its period is one of twelve that run one tick long (VoxProbe 2's Pitch
                             * sweep, VoxProbe 10's register sweep, both units), so the reset default runs 92 ticks */
#define SJ_DEFAULT_BEND 5

void sj_get_controls(const sj_chip *sj, sj_controls *c);

/* values are clamped to the ranges above; an invalid pending_code is
 * dropped */
void sj_set_controls(sj_chip *sj, const sj_controls *c);

#ifdef __cplusplus
}
#endif

#endif /* SPEAKJET_H */
