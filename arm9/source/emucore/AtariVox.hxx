#ifndef ATARIVOX_HXX
#define ATARIVOX_HXX

#include "SaveKey.hxx"
#include "AtariVoxSerial.hxx"
#include "speakjetfp.h"

class AtariVox : public SaveKey
{
  public:
    enum Gain { Gain2x, Gain3x, Gain4x, GainHalf, Gain1x, Gain1Half, GainCount };
    enum SampleRate { Rate22050, Rate44100, Rate48000, Rate16000, Rate11025, RateCount };
    AtariVox(Jack jack, const Event& event, uInt32 cpuRate, uInt32 sampleRate,
             Gain gain = Gain2x, SampleRate rate = Rate22050,
             sjfp_cache_progress progress = NULL, const uInt8* image = NULL, uInt32 size = 0,
             const char* cachePath = NULL, const char* md5 = NULL);
    virtual ~AtariVox();

    virtual bool read(DigitalPin pin);
    virtual void write(DigitalPin pin, bool value);
    using SaveKey::read;

    void advance();
    int mix(int tiaSample);
    void setGain(Gain gain);
    bool hasROMSpeech() const { return myROM != NULL; }
    bool romSpeechTimedOut() const { return myROMTimedOut; }
    bool speechCacheStorageFailed() const { return myCacheStorageError; }
    // Restore console cycles first, with the audio consumer paused.
    void resetSpeech(bool serialLine);

    struct AudioStats
    {
      unsigned queued;
      uInt32 underruns, overruns, clipped;
    };
    AudioStats audioStats() const;

#if ATARIVOX_PROFILE
    struct ROMStats
    {
      sjfp_rom_stats synthesis;
      uInt8 recent[8];
      unsigned recentLength;
    };
    ROMStats takeROMStats();
#endif

  private:
    void configureSpeech();
    void prepareSpeechCache(const uInt8* image, uInt32 size,
                            sjfp_cache_progress progress, const char* cachePath, const char* md5);
    void cacheStorageError(const char* operation, const char* path);
    void advanceTo(uInt32 cycles, bool render);
    void renderTo(uInt32 cycles);

    static const unsigned AudioSize = 2048;
    sj_chip* myChip;
    sjfp_rom_bank* myROM;
    bool myROMWarned;
    bool myROMTimedOut;
    bool myCacheStorageError;
#if ATARIVOX_PROFILE
    sjfp_rom_stats myROMStats;
    uInt8 myROMRecent[8];
    unsigned myROMRecentLength;
#endif
    AtariVoxSerial mySerial;
    const uInt32 myCpuRate, mySampleRate, mySynthesisRate;
    uInt32 myRenderCycle, myCycleFraction, myResamplePhase;
    int64_t mySampleSum;
    unsigned mySampleCount;
    bool myClockStarted;
    const unsigned myAudioPrefill, myAudioLowWater, myAudioHighWater;
    int16_t myAudio[AudioSize];
    volatile unsigned myAudioRead, myAudioWrite;
    unsigned myAudioFraction, myAudioGain;
    int myLastSpeech, myTiaDC;
    volatile int mySpeechGainHalf;
    bool myAudioPlaying;
    volatile uInt32 myUnderruns, myOverruns, mySynthClips, myMixClips;
};

extern AtariVox* gAtariVox;

#endif
