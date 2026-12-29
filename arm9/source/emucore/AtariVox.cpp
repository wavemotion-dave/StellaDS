#include "AtariVox.hxx"
#include "AtariVoxProfile.hxx"
#include "System.hxx"
#include <cassert>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <nds.h>
#include <string>

class ROMPrepareDeadline
{
  public:
    ROMPrepareDeadline() : myLast(0), myElapsed(0)
    {
      const int ime = enterCriticalSection();
      myControl = TIMER3_CR;
      myData = TIMER3_DATA;
      TIMER3_CR = 0;
      TIMER3_DATA = 0;
      TIMER3_CR = TIMER_ENABLE | TIMER_DIV_1024;
      leaveCriticalSection(ime);
    }

    ~ROMPrepareDeadline()
    {
      const int ime = enterCriticalSection();
      TIMER3_CR = 0;
      TIMER3_DATA = myData;
      TIMER3_CR = myControl;
      leaveCriticalSection(ime);
    }

    static bool expired(void* context)
    {
      ROMPrepareDeadline& clock = *static_cast<ROMPrepareDeadline*>(context);
      const uint16_t now = TIMER3_DATA;
      clock.myElapsed += static_cast<uint16_t>(now - clock.myLast);
      clock.myLast = now;
      return clock.myElapsed >= BUS_CLOCK * 90u / 1024u;
    }

  private:
    uint16_t myControl, myData, myLast;
    uint32_t myElapsed;
};

AtariVox* gAtariVox = NULL;

static int64_t averageSample(int64_t sum, unsigned count)
{
  if (sum < INT32_MIN || sum > INT32_MAX) return sum / count;
  const int32_t value = static_cast<int32_t>(sum);
  switch (count)
  {
    case 1: return value;
    case 2: return value / 2;
    case 3: return value / 3;
    case 4: return value / 4;
    case 5: return value / 5;
    default: return value / static_cast<int32_t>(count);
  }
}

static uInt32 synthesisRate(AtariVox::SampleRate rate)
{
  static const uInt32 rates[AtariVox::RateCount] = {22050, 44100, 48000, 16000, 11025};
  assert(static_cast<unsigned>(rate) < AtariVox::RateCount);
  return rates[rate];
}

AtariVox::AtariVox(Jack jack, const Event& event, uInt32 cpuRate, uInt32 sampleRate,
                   Gain gain, SampleRate rate, sjfp_cache_progress progress,
                   const uInt8* image, uInt32 size, const char* cachePath, const char* md5)
  : SaveKey(jack, event), myChip(sj_new()), myROM(NULL), myROMWarned(false),
    myROMTimedOut(false), myCacheStorageError(false), mySerial(cpuRate),
    myCpuRate(cpuRate), mySampleRate(sampleRate), mySynthesisRate(synthesisRate(rate)),
    myRenderCycle(0), myCycleFraction(0), myResamplePhase(0), mySampleSum(0),
    mySampleCount(0), myClockStarted(false),
    myAudioPrefill(sampleRate / 30), myAudioLowWater(sampleRate / 60),
    myAudioHighWater(sampleRate / 20 < AudioSize - 2 ? sampleRate / 20 : AudioSize - 2),
    myAudioRead(0), myAudioWrite(0), myAudioFraction(0), myAudioGain(0),
    myLastSpeech(0), myTiaDC(0), mySpeechGainHalf(4), myAudioPlaying(false),
    myUnderruns(0), myOverruns(0), mySynthClips(0), myMixClips(0)
{
#if ATARIVOX_PROFILE
  memset(&myROMStats, 0, sizeof myROMStats);
  myROMRecentLength = 0;
#endif
  if (!myChip)
  {
    fprintf(stderr, "AtariVox: unable to allocate SpeakJet\n");
    abort();
  }
  if (image || cachePath)
    prepareSpeechCache(image, size, progress, cachePath, md5);
  configureSpeech();
  setGain(gain);
  gAtariVox = this;
#if ATARIVOX_PROFILE
  AtariVoxProfile::start();
#endif
}

void AtariVox::cacheStorageError(const char* operation, const char* path)
{
  myCacheStorageError = true;
  fprintf(stderr, "AtariVox: unable to %s speech cache '%s': %s\n",
          operation, path, strerror(errno ? errno : EIO));
}

void AtariVox::prepareSpeechCache(const uInt8* image, uInt32 size,
                                 sjfp_cache_progress progress, const char* cachePath, const char* md5)
{
  bool replaceInvalid = false;
  sjfp_rom_result result = SJFP_ROM_UNSUPPORTED;
  if (cachePath && (!*cachePath || !md5 || strlen(md5) != 32))
  {
    errno = EINVAL;
    cacheStorageError("identify", cachePath);
    cachePath = NULL;
  }
  if (cachePath)
  {
    FILE* file = fopen(cachePath, "rb");
    if (file)
    {
      char loading[] = "Loading speech cache...";
      myROM = sjfp_load_rom_bank(file, md5, &result, progress, loading);
      if (result == SJFP_ROM_IO) cacheStorageError("read", cachePath);
      if (fclose(file)) cacheStorageError("close", cachePath);
      if (myROM) return;
      if (result == SJFP_ROM_NOMEM)
      {
        fprintf(stderr, "AtariVox: unable to allocate stored speech cache\n");
        abort();
      }
      if (result != SJFP_ROM_IO)
      {
        replaceInvalid = result == SJFP_ROM_INVALID_CACHE;
        fprintf(stderr, "AtariVox: invalid, outdated or unsupported speech cache '%s'; rebuilding\n",
                cachePath);
      }
    }
    else if (errno != ENOENT) cacheStorageError("open", cachePath);
  }
  char building[] = "Building speech cache...";
  {
    ROMPrepareDeadline deadline;
    myROM = sjfp_new_rom_bank_bounded(image, size, &result, progress, building,
                                     ROMPrepareDeadline::expired, &deadline);
  }
  myROMTimedOut = result == SJFP_ROM_TIMEOUT;
  if (result == SJFP_ROM_NOMEM)
  {
    fprintf(stderr, "AtariVox: unable to allocate ROM speech cache\n");
    abort();
  }
  if (myROMTimedOut)
    fprintf(stderr, "AtariVox: ROM speech preparation exceeded 90 seconds; using FULL synthesis\n");
  else if (!myROM)
    fprintf(stderr, "AtariVox: unsupported ROM speech tables; using FULL synthesis\n");
  if (!myROM || !cachePath) return;

  const std::string temporary = std::string(cachePath) + ".tmp";
  FILE* file = fopen(temporary.c_str(), "wb");
  if (!file) { cacheStorageError("create", temporary.c_str()); return; }
  const bool written = sjfp_save_rom_bank(file, myROM, md5, progress, building);
  if (!written) cacheStorageError("write", temporary.c_str());
  const bool closed = fclose(file) == 0;
  if (!closed) cacheStorageError("close", temporary.c_str());
  int published = -1;
  if (written && closed)
  {
    published = rename(temporary.c_str(), cachePath);
    // Some FAT implementations do not replace an existing destination.
    if (published && errno == EEXIST && replaceInvalid && remove(cachePath) == 0)
      published = rename(temporary.c_str(), cachePath);
    if (published) cacheStorageError("publish", cachePath);
  }
  if (published && remove(temporary.c_str()) && errno != ENOENT)
    cacheStorageError("remove partial", temporary.c_str());
}

void AtariVox::configureSpeech()
{
  sjfp_set_rom_bank(myChip, myROM);
  sj_set_output(myChip, SJ_OUTPUT_ATARIVOX);
  if (!sjfp_set_sample_rate(myChip, mySynthesisRate))
  {
    fprintf(stderr, "AtariVox: unsupported SpeakJet sample rate\n");
    abort();
  }
}

void AtariVox::setGain(Gain gain)
{
  static const int halfUnits[GainCount] = {4, 6, 8, 1, 2, 3};
  assert(static_cast<unsigned>(gain) < GainCount);
  mySpeechGainHalf = halfUnits[gain];
}

void AtariVox::resetSpeech(bool serialLine)
{
#if ATARIVOX_PROFILE
  memset(&myROMStats, 0, sizeof myROMStats);
  myROMRecentLength = 0;
#endif
  sj_power_on(myChip);
  configureSpeech();
  mySerial = AtariVoxSerial(myCpuRate, serialLine);
  myRenderCycle = gTotalSystemCycles + static_cast<uInt32>(gSystemCycles);
  myClockStarted = true;
  myCycleFraction = myResamplePhase = 0;
  mySampleSum = 0;
  mySampleCount = 0;
  myAudioRead = myAudioWrite = 0;
  myAudioFraction = myAudioGain = 0;
  myLastSpeech = myTiaDC = 0;
  myAudioPlaying = false;
}

AtariVox::~AtariVox()
{
#if ATARIVOX_PROFILE
  AtariVoxProfile::stop();
#endif
  gAtariVox = NULL;
  sj_free(myChip);
  sjfp_free_rom_bank(myROM);
}

bool AtariVox::read(DigitalPin pin)
{
  if (pin == Two)
  {
    advance();
    // AtariVox inverts SpeakJet's Buffer Half Full output: READY is active high.
    return !sj_buffer_half_full(myChip);
  }
  return SaveKey::read(pin);
}

void AtariVox::write(DigitalPin pin, bool value)
{
  AVOX_PROFILE_SCOPE(Plumbing);
  if (pin == One)
  {
    uInt32 now = gTotalSystemCycles + static_cast<uInt32>(gSystemCycles);
    advanceTo(now, false);
    mySerial.write(now, value);
  }
  else
    SaveKey::write(pin, value);
}

void AtariVox::advance()
{
  advanceTo(gTotalSystemCycles + static_cast<uInt32>(gSystemCycles), true);
}

void AtariVox::advanceTo(uInt32 cycles, bool render)
{
  AVOX_PROFILE_SCOPE(Plumbing);
  if (!myClockStarted)
  {
    myRenderCycle = cycles;
    myClockStarted = true;
  }

  uint32_t byteCycle;
  uint8_t byte;
  while (mySerial.advance(cycles, byteCycle, byte))
  {
    renderTo(byteCycle);
#if ATARIVOX_PROFILE
    if (myROM)
    {
      if (myROMRecentLength == sizeof myROMRecent)
      {
        memmove(myROMRecent, myROMRecent + 1, sizeof myROMRecent - 1);
        --myROMRecentLength;
      }
      myROMRecent[myROMRecentLength++] = byte;
    }
#endif
    // A full hardware FIFO drops the incoming byte.
    sj_write_byte(myChip, byte);
    // Serial power-on resets also clear the host's output mode and rate.
    configureSpeech();
  }
  if (render) renderTo(cycles);
}

void AtariVox::renderTo(uInt32 cycles)
{
  uInt32 elapsed = cycles - myRenderCycle;
  myRenderCycle = cycles;
  int32_t samples[64];

  // Bound the product to 32 bits, including long gaps between controller reads.
  while (elapsed)
  {
    const uInt32 step = elapsed < 65536 ? elapsed : 65535;
    elapsed -= step;
    const uInt32 ticks = step * mySynthesisRate + myCycleFraction;
    if (ticks < myCpuRate)
    {
      myCycleFraction = ticks;
      continue;
    }
    uInt32 count = ticks / myCpuRate;
    myCycleFraction = ticks % myCpuRate;

    while (count)
    {
      const unsigned n = count < 64 ? count : 64;
      {
        AVOX_PROFILE_SCOPE(Speech);
        sj_render_q15(myChip, samples, n);
      }
#if ATARIVOX_PROFILE
      if (myROM)
      {
        const sjfp_rom_stats block = sjfp_take_rom_stats(myChip);
        myROMStats.cached += block.cached;
        myROMStats.full += block.full;
        myROMStats.no_prefix += block.no_prefix;
        myROMStats.misses += block.misses;
        myROMStats.attached = block.attached;
        if (!myROMStats.prefix_length && block.prefix_length)
        {
          myROMStats.prefix_length = block.prefix_length;
          memcpy(myROMStats.prefix, block.prefix, sizeof myROMStats.prefix);
        }
      }
#endif
      if (myROM && !myROMWarned && sjfp_rom_mismatch(myChip))
      {
        fprintf(stderr, "AtariVox: speech differs from ROM cache; unmatched words use FULL synthesis\n");
        myROMWarned = true;
      }

      for (unsigned i = 0; i < n; ++i)
      {
        mySampleSum += samples[i];
        ++mySampleCount;
        myResamplePhase += mySampleRate;
        if (myResamplePhase >= mySynthesisRate)
        {
          const int64_t averaged = averageSample(mySampleSum, mySampleCount);
          do
          {
            myResamplePhase -= mySynthesisRate;
            int64_t sample = averaged;
            if (sample > 32767) { sample = 32767; ++mySynthClips; }
            if (sample < -32768) { sample = -32768; ++mySynthClips; }
            const unsigned next = (myAudioWrite + 1) & (AudioSize - 1);
            if (next != myAudioRead)
            {
              myAudio[myAudioWrite] = static_cast<int16_t>(sample);
              asm volatile("" ::: "memory");
              myAudioWrite = next;
            }
            else
              ++myOverruns;
          } while (myResamplePhase >= mySynthesisRate);
          mySampleSum = 0;
          mySampleCount = 0;
        }
      }
      count -= n;
    }
  }
}

#if ATARIVOX_PROFILE
AtariVox::ROMStats AtariVox::takeROMStats()
{
  ROMStats result = {};
  result.synthesis = myROMStats;
  result.recentLength = myROMRecentLength;
  memcpy(result.recent, myROMRecent, myROMRecentLength);
  myROMStats.cached = myROMStats.full = myROMStats.no_prefix = myROMStats.misses = 0;
  return result;
}
#endif

int AtariVox::mix(int tiaSample)
{
  AVOX_PROFILE_SCOPE(Plumbing);
  const unsigned read = myAudioRead;
  const unsigned available = (myAudioWrite - read) & (AudioSize - 1);
  if (!myAudioPlaying && available >= myAudioPrefill)
  {
    myAudioPlaying = true;
    myAudioFraction = 0;
    myAudioGain = 0;
  }
  if (myAudioPlaying && !available)
  {
    myAudioPlaying = false;
    ++myUnderruns;
  }

  if (myAudioPlaying)
  {
    int speech = myAudio[read];
    if (myAudioFraction && available > 1)
      speech += (myAudio[(read + 1) & (AudioSize - 1)] - speech) *
                  static_cast<int>(myAudioFraction) / 4096;

    // The DS timer and emulated frame clock are independent. Correct small
    // drift near the queue limits without advancing the speech chip itself.
    unsigned step = 4096;
    if (available < myAudioLowWater)
    {
      const unsigned deficit = myAudioLowWater - available;
      step -= deficit < 64 ? deficit : 64;
    }
    else if (available > myAudioHighWater)
    {
      const unsigned excess = available - myAudioHighWater;
      step += excess < 64 ? excess : 64;
    }
    myAudioFraction += step;
    unsigned consumed = myAudioFraction / 4096;
    myAudioFraction %= 4096;
    if (consumed > available)
    {
      consumed = available;
      myAudioFraction = 0;
    }
    myAudioRead = (read + consumed) & (AudioSize - 1);
    if (myAudioGain < 64)
      speech = speech * static_cast<int>(++myAudioGain) / 64;
    myLastSpeech = speech;
  }
  else
  {
    // Fade a true underrun instead of stepping abruptly to zero.
    const int magnitude = myLastSpeech < 0 ? -myLastSpeech : myLastSpeech;
    const int decay = (magnitude + 31) / 32;
    myLastSpeech += myLastSpeech < 0 ? decay : -decay;
  }

  // TIA samples are unipolar. Remove DC without attenuating game audio.
  myTiaDC += (tiaSample * 256 - myTiaDC) / 512;
  const int sample = tiaSample - myTiaDC / 256 +
      myLastSpeech * mySpeechGainHalf / 2;
  if (sample > 32767) { ++myMixClips; return 32767; }
  if (sample < -32768) { ++myMixClips; return -32768; }
  return sample;
}

AtariVox::AudioStats AtariVox::audioStats() const
{
  AudioStats stats;
  stats.queued = (myAudioWrite - myAudioRead) & (AudioSize - 1);
  stats.underruns = myUnderruns;
  stats.overruns = myOverruns;
  stats.clipped = mySynthClips + myMixClips;
  return stats;
}
