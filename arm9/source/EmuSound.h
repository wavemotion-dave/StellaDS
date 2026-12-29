#ifndef EMU_SOUND_H
#define EMU_SOUND_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  EMUARM7_INIT_SND = 0x123C,
  EMUARM7_STOP_SND = 0x123D,
  EMUARM7_PLAY_SND = 0x123E,
  EMUARM7_QUERY_SND = 0x123F
} FifoMesType;

enum { EMU_SOUND_CHANNEL = 1, EMU_SOUND_FREQUENCY = 44100 };
#define EMU_SOUND_QUERY_TAG (1u << 30)

typedef struct EmuSoundState {
  uint32_t control, source, timer, repeat, length, master, configuration, request, errors;
} EmuSoundState;

static inline bool emuSoundStateReady(const EmuSoundState* state, uint32_t source)
{
  const uint32_t playback = (1u << 31) | (1u << 29) | (1u << 27);
  return (state->control & ((1u << 31) | (3u << 29) | (3u << 27))) == playback &&
         (state->control & 127) != 0 &&
         (state->master & (1u << 15)) != 0 && (state->master & 127) != 0 &&
         state->source == source && state->length == 1 && state->repeat == 0 &&
         state->timer == (uint16_t)(-0x1000000 / EMU_SOUND_FREQUENCY);
}

#endif
