#include "../arm9/source/EmuSound.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;

enum { FIFO_USER_01 = 8 };
#define SOUND_FREQ(n) (-0x1000000 / (n))
#define SCHANNEL_ENABLE (1u << 31)
#define SOUND_REPEAT (1u << 27)
#define SOUND_ONE_SHOT (1u << 28)
#define SOUND_VOL(n) (n)
#define SOUND_PAN(n) ((n) << 16)
#define SOUND_SET_VOLUME (1 << 20)
#define SOUND_SET_PAN (2 << 20)
#define SOUND_SET_FREQ (3 << 20)
#define SOUND_SET_WAVEDUTY (4 << 20)
#define SOUND_KILL (5 << 20)
#define SOUND_PAUSE (6 << 20)
#define SOUND_RESUME (7 << 20)

static u32 controls[16], sources[16], lengths[16];
static u16 timers[16], repeats[16], master;
#define SCHANNEL_CR(n) controls[n]
#define SCHANNEL_SOURCE(n) sources[n]
#define SCHANNEL_LENGTH(n) lengths[n]
#define SCHANNEL_TIMER(n) timers[n]
#define SCHANNEL_REPEAT_POINT(n) repeats[n]
#define REG_SOUNDCNT master

typedef struct FifoMessage {
  int type;
  struct {
    void* data;
    int freq, volume, pan, loop, format, loopPoint, dataSize;
  } SoundPlay;
} FifoMessage;

static FifoMessage incoming;
static EmuSoundState reply;
static unsigned replies;
static unsigned incomingBytes = sizeof incoming, discarded;
static bool replyAvailable = true;

static int fifoGetDatamsg(int channel, int bytes, u8* data)
{
  assert(channel == FIFO_USER_01);
  if (!bytes) {
    assert(!data);
    ++discarded;
    return 0;
  }
  assert(bytes == incomingBytes);
  memcpy(data, &incoming, bytes);
  return bytes;
}

static bool fifoSendDatamsg(int channel, int bytes, u8* data)
{
  assert(channel == FIFO_USER_01 && bytes == sizeof reply);
  if (!replyAvailable) return false;
  memcpy(&reply, data, bytes);
  ++replies;
  return true;
}

static void fifoSetDatamsgHandler(int channel, void (*handler)(int, void*), void* data)
{
  (void)channel; (void)handler; (void)data;
}

static void fifoSetValue32Handler(int channel, void (*handler)(u32, void*), void* data)
{
  (void)channel; (void)handler; (void)data;
}

#include "emu_sound_handler.inc"

static void query(unsigned request)
{
  const unsigned previous = replies;
  soundEmuCommandHandler(EMU_SOUND_QUERY_TAG | (request << 16) | EMUARM7_QUERY_SND, NULL);
  assert(replies == previous + 1 && reply.request == request);
}

int main(void)
{
  const u32 source = 0x022aa974;
  incoming.type = EMUARM7_PLAY_SND;
  incoming.SoundPlay.data = (void*)(uintptr_t)source;
  incoming.SoundPlay.freq = EMU_SOUND_FREQUENCY;
  incoming.SoundPlay.volume = 127;
  incoming.SoundPlay.pan = 64;
  incoming.SoundPlay.loop = 1;
  incoming.SoundPlay.format = (EMU_SOUND_CHANNEL << 4) | 1;
  incoming.SoundPlay.dataSize = 1;
  master = (1 << 15) | 127;
  soundEmuDataHandler(sizeof incoming, NULL);
  query(1);
  assert(emuSoundStateReady(&reply, source) && reply.configuration == 1);

  // Readback must use the shadow for hardware write-only registers.
  sources[EMU_SOUND_CHANNEL] = timers[EMU_SOUND_CHANNEL] = lengths[EMU_SOUND_CHANNEL] = 0;
  query(2);
  assert(emuSoundStateReady(&reply, source));
  master = 0;
  query(3);
  assert(!emuSoundStateReady(&reply, source) && reply.control && !reply.master);
  controls[EMU_SOUND_CHANNEL] = 0;
  query(4);
  assert(!emuSoundStateReady(&reply, source) && !reply.control && !reply.master);

  master = (1 << 15) | 127;
  soundEmuDataHandler(sizeof incoming, NULL);
  query(5);
  assert(emuSoundStateReady(&reply, source) && reply.configuration == 2);
  assert(sources[EMU_SOUND_CHANNEL] == source &&
         timers[EMU_SOUND_CHANNEL] == (u16)SOUND_FREQ(EMU_SOUND_FREQUENCY) &&
         lengths[EMU_SOUND_CHANNEL] == 1 && repeats[EMU_SOUND_CHANNEL] == 0);

  soundEmuCommandHandler(SOUND_PAUSE | (EMU_SOUND_CHANNEL << 16), NULL);
  query(6);
  assert(!emuSoundStateReady(&reply, source));
  soundEmuCommandHandler(SOUND_RESUME | (EMU_SOUND_CHANNEL << 16), NULL);
  query(7);
  assert(emuSoundStateReady(&reply, source));
  soundEmuCommandHandler(SOUND_SET_VOLUME | (EMU_SOUND_CHANNEL << 16), NULL);
  query(8);
  assert(!emuSoundStateReady(&reply, source));
  soundEmuCommandHandler(SOUND_SET_VOLUME | (EMU_SOUND_CHANNEL << 16) | 127, NULL);
  query(9);
  assert(emuSoundStateReady(&reply, source));
  query(0x3FFF);
  query(0);
  incomingBytes = sizeof incoming + 8;
  soundEmuDataHandler(incomingBytes, NULL);
  incomingBytes = sizeof incoming;
  query(10);
  assert(discarded == 1 && reply.errors == 1 && reply.configuration == 2 &&
         emuSoundStateReady(&reply, source));
  incoming.type = 0xFFFF;
  soundEmuDataHandler(sizeof incoming, NULL);
  query(11);
  assert(reply.errors == 2 && reply.configuration == 2 && emuSoundStateReady(&reply, source));
  const unsigned beforeFrequency = replies;
  soundEmuCommandHandler(SOUND_SET_FREQ | (EMU_SOUND_CHANNEL << 16) | EMUARM7_QUERY_SND, NULL);
  assert(replies == beforeFrequency && timers[EMU_SOUND_CHANNEL] == (u16)SOUND_FREQ(EMUARM7_QUERY_SND));
  query(12);
  assert(reply.timer == timers[EMU_SOUND_CHANNEL] && !emuSoundStateReady(&reply, source));
  replyAvailable = false;
  soundEmuCommandHandler(EMU_SOUND_QUERY_TAG | EMUARM7_QUERY_SND, NULL);
  assert(replies == beforeFrequency + 1);
  replyAvailable = true;
  query(13);
  assert(reply.errors == 3);
  puts("ARM7 audio: state queries, stopped-channel recovery, IPC errors and existing commands OK");
}
