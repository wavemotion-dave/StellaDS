#include "AtariVox.hxx"
#include "Cart.hxx"
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>
#include <cstdlib>
#include <cerrno>
#include <unistd.h>
#include <nds.h>

static_assert(sizeof(CartInfo) == 75 && offsetof(CartInfo, atariVoxGain) == 66 &&
              offsetof(CartInfo, atariVoxRate) == 67 && offsetof(CartInfo, spare8_0) == 68 &&
              offsetof(CartInfo, spare1_1) == 69, "Saved CartInfo layout must remain unchanged");

class Event {};

Int32 gSystemCycles = 0;
uInt32 gTotalSystemCycles = 0;
static int sdaWrites = 0, sclWrites = 0;

Controller::Controller(Jack jack, const Event& event) : myJack(jack), myEvent(event) {}
Controller::~Controller() {}
const Int32 Controller::maximumResistance = 1000000;
const Int32 Controller::minimumResistance = 0;

SaveKey::SaveKey(Jack jack, const Event& event)
  : Controller(jack, event), myEEPROM(NULL), bUseSaveKey(false) {}
SaveKey::~SaveKey() {}
bool SaveKey::read(DigitalPin pin) { return pin != Three; }
Int32 SaveKey::read(AnalogPin) { return maximumResistance; }
void SaveKey::write(DigitalPin pin, bool)
{
  if (pin == Three) ++sdaWrites;
  if (pin == Four) ++sclWrites;
}
void SaveKey::systemCyclesReset() {}

static const uint32_t Cpu = 1193191;

static uint32_t bitCycle(uint32_t start, unsigned bit)
{
  return start + (static_cast<uint64_t>(Cpu) * bit + 9600) / 19200;
}

static void setTime(uint32_t cycles)
{
  gTotalSystemCycles = (cycles / 997) * 997;
  gSystemCycles = cycles % 997;
}

static void checkSerial(uint32_t rate, uint32_t start, uint8_t input, bool stop,
                        unsigned bitCycles = 0)
{
  AtariVoxSerial serial(rate);
  uint32_t byteCycle = 0;
  uint8_t output = 0;
  serial.write(start, false);
  for (unsigned bit = 1; bit <= 9; ++bit)
  {
    uint32_t now = start + (bitCycles ? bitCycles * bit :
        (static_cast<uint64_t>(rate) * bit + 9600) / 19200);
    assert(!serial.advance(now, byteCycle, output));
    serial.write(now, bit == 9 ? stop : (input >> (bit - 1)) & 1);
    // RIOT writes can repeat the current pin level.
    serial.write(now, bit == 9 ? stop : (input >> (bit - 1)) & 1);
  }
  const uint32_t end = start + (bitCycles ? bitCycles * 10 :
      (static_cast<uint64_t>(rate) * 10 + 9600) / 19200);
  bool received = serial.advance(end, byteCycle, output);
  assert(received == stop);
  if (received) assert(output == input);
}

static void sendByte(AtariVox& vox, uint32_t start, uint8_t byte)
{
  setTime(start);
  vox.write(Controller::One, false);
  for (unsigned bit = 1; bit <= 9; ++bit)
  {
    setTime(bitCycle(start, bit));
    vox.write(Controller::One, bit == 9 ? true : (byte >> (bit - 1)) & 1);
  }
}

static void checkRenderGaps(unsigned sampleRate,
                            AtariVox::SampleRate rate = AtariVox::Rate22050)
{
  setTime(0);
  Event event;
  AtariVox batched(Controller::Right, event, Cpu, sampleRate, AtariVox::Gain2x, rate);
  AtariVox incremental(Controller::Right, event, Cpu, sampleRate, AtariVox::Gain2x, rate);
  batched.advance();
  incremental.advance();
  sendByte(batched, 100, 128);
  sendByte(incremental, 100, 128);
  for (unsigned now = 800; now < 70000; now += 137)
  {
    setTime(now);
    incremental.advance();
  }
  setTime(70000);
  incremental.advance();
  batched.advance();
  for (unsigned i = 0; i < 2048; ++i)
    assert(batched.mix(0) == incremental.mix(0));
}

static void checkSerialPowerReset(AtariVox::Gain initialGain,
                                 AtariVox::SampleRate mode, unsigned rate)
{
  setTime(0);
  Event event;
  AtariVox vox(Controller::Right, event, Cpu, rate, initialGain, mode);
  AtariVox mixed(Controller::Right, event, Cpu, rate, initialGain, mode);
  vox.advance();
  mixed.advance();
  sj_chip* reference = sj_new();
  assert(reference);
  sj_set_output(reference, SJ_OUTPUT_ATARIVOX);
  assert(sjfp_set_sample_rate(reference, rate));
  std::vector<int> expected;
  uint32_t previous = 0, fraction = 0, sourceClips = 0;
  auto renderReference = [&](uint32_t now)
  {
    uint64_t ticks = static_cast<uint64_t>(now - previous) * rate + fraction;
    unsigned count = ticks / Cpu;
    fraction = ticks % Cpu;
    previous = now;
    std::vector<int32_t> samples(count);
    sj_render_q15(reference, samples.data(), count);
    for (int32_t sample : samples)
    {
      if (sample > 32767) { sample = 32767; ++sourceClips; }
      if (sample < -32768) { sample = -32768; ++sourceClips; }
      expected.push_back(sample);
    }
  };

  const uint8_t bytes[] = {'\\', '0', 'W', 128};
  for (unsigned i = 0; i < sizeof bytes; ++i)
  {
    uint32_t start = bitCycle(100, i * 10);
    sendByte(vox, start, bytes[i]);
    sendByte(mixed, start, bytes[i]);
    uint32_t completed = start + (static_cast<uint64_t>(Cpu) * 19 + 38399) / 38400;
    renderReference(completed);
    assert(sj_write_byte(reference, bytes[i]));
    sj_set_output(reference, SJ_OUTPUT_ATARIVOX);
    assert(sjfp_set_sample_rate(reference, rate));
  }
  uint32_t end = bitCycle(100, 40) + Cpu / 30;
  setTime(end);
  vox.advance();
  mixed.advance();
  renderReference(end);
  assert(expected.size() < 2048);
  bool heard = false;
  unsigned mixClips = 0;
  AtariVox::Gain gain = initialGain;
  const int halfUnits[] = {4, 6, 8, 1, 2, 3};
  // Compare before draining into the adaptive playback low-water region.
  for (unsigned i = 0; i < expected.size() - rate / 60; ++i)
  {
    if (i == rate / 120)
    {
      gain = static_cast<AtariVox::Gain>((initialGain + 1) % AtariVox::GainCount);
      vox.setGain(gain);
      mixed.setGain(gain);
    }
    int sample = expected[i];
    if (i < 64) sample = sample * static_cast<int>(i + 1) / 64;
    sample = sample * halfUnits[gain] / 2;
    if (sample > 32767) { sample = 32767; ++mixClips; }
    if (sample < -32768) { sample = -32768; ++mixClips; }
    if (sample) heard = true;
    assert(vox.mix(0) == sample);
    const int combined = mixed.mix(i & 1 ? 30720 : 0);
    assert(combined - sample >= -30720 && combined - sample <= 30720);
  }
  assert(heard);
  assert(vox.audioStats().clipped == sourceClips + mixClips);
  sj_free(reference);
}

static void checkPlaybackClocks(unsigned sampleRate, int skew, AtariVox::SampleRate mode)
{
  setTime(0);
  Event event;
  AtariVox vox(Controller::Right, event, Cpu, sampleRate, AtariVox::Gain2x, mode);
  vox.advance();
  unsigned phase = 0, phrases = 0;
  bool heard = false;
  for (unsigned frame = 0; frame < 7200; ++frame)
  {
    if (!(frame % 300))
    {
      if (frame) { assert(heard); ++phrases; }
      heard = false;
      sendByte(vox, static_cast<uint64_t>(frame) * Cpu / 60 + 100, 128);
    }
    setTime(static_cast<uint64_t>(frame + 1) * Cpu / 60);
    vox.advance();
    phase += sampleRate * (1000 + skew);
    int count = phase / 60000;
    phase %= 60000;
    // Audio interrupts may fall either side of the main-thread frame update.
    if (frame % 6 == 0) count += sampleRate / 600;
    if (frame % 6 == 1) count -= sampleRate / 600;
    while (count-- > 0)
    {
      const int sample = vox.mix(0);
      assert(sample >= -32768 && sample <= 32767);
      if (sample) heard = true;
    }
    const AtariVox::AudioStats stats = vox.audioStats();
    assert(stats.underruns == 0);
    assert(stats.overruns == 0);
  }
  assert(heard && phrases == 23);
}

static void checkAudioRecovery()
{
  setTime(0);
  Event event;
  AtariVox vox(Controller::Right, event, Cpu, 20933);
  vox.advance();
  sendByte(vox, 100, 128);
  setTime(Cpu / 60);
  vox.advance();
  const unsigned queued = vox.audioStats().queued;
  for (unsigned i = 0; i < 500; ++i) assert(vox.mix(0) == 0);
  assert(vox.audioStats().queued == queued);
  assert(vox.audioStats().underruns == 0);

  setTime(Cpu / 25);
  vox.advance();
  int last = 0;
  while (vox.audioStats().queued) last = vox.mix(0);
  assert(last != 0);
  const int faded = vox.mix(0);
  assert(faded != 0);
  assert(faded <= (last > 0 ? last : 0));
  assert(faded >= (last < 0 ? last : 0));
  for (unsigned i = 0; i < 512; ++i) vox.mix(0);
  assert(vox.mix(0) == 0);
  assert(vox.audioStats().underruns == 1);

  setTime(Cpu / 25 + Cpu / 60);
  vox.advance();
  for (unsigned i = 0; i < 100; ++i) assert(vox.mix(0) == 0);
  setTime(Cpu / 25 + Cpu / 30 + 100);
  vox.advance();
  bool heard = false;
  for (unsigned i = 0; i < 300; ++i)
    if (vox.mix(0)) heard = true;
  assert(heard);
  assert(vox.audioStats().underruns == 1);
  assert(vox.audioStats().overruns == 0);

  setTime(Cpu / 2);
  vox.advance();
  assert(vox.audioStats().queued == 2047);
  assert(vox.audioStats().overruns > 0);
}

static void checkTiaGain()
{
  Event event;
  AtariVox vox(Controller::Right, event, Cpu, 20933);
  assert(vox.mix(30720) > 30000);
  for (unsigned i = 0; i < 8192; ++i) vox.mix(30720);
  assert(vox.mix(30720) <= 2);
  int low = 32767, high = -32768;
  for (unsigned i = 0; i < 8192; ++i)
  {
    const int sample = vox.mix(i & 1 ? 30720 : 0);
    if (i > 4096)
    {
      if (sample < low) low = sample;
      if (sample > high) high = sample;
    }
  }
  assert(low < -15300 && high > 15300);
  assert(high - low > 30600 && high - low <= 30720);
  assert(vox.audioStats().clipped == 0);
}

static void checkRestoreReset(bool forward, bool serialLine, AtariVox::SampleRate mode)
{
  setTime(0);
  Event event;
  AtariVox vox(Controller::Right, event, Cpu, 20933, AtariVox::Gain3x, mode);
  vox.advance();
  sendByte(vox, 100, 128);
  setTime(Cpu / 20);
  vox.advance();
  bool heard = false;
  for (unsigned i = 0; i < 1000; ++i)
    if (vox.mix(0)) heard = true;
  assert(heard);
  for (unsigned i = 0; i < 50; ++i) vox.mix(30720);

  uint32_t start = Cpu / 20 + 100;
  for (unsigned i = 0; i < 40; ++i)
    sendByte(vox, bitCycle(start, i * 10), 6);
  setTime(bitCycle(start, 400));
  assert(!vox.read(Controller::Two));
  const uint8_t commands[] = {'\\', '0', 'S', '\\'};
  start = bitCycle(start, 401);
  for (unsigned i = 0; i < sizeof commands; ++i)
    sendByte(vox, bitCycle(start, i * 10), commands[i]);
  setTime(bitCycle(start, 41));
  vox.write(Controller::One, false);
  setTime(bitCycle(start, 43));
  vox.write(Controller::One, true);

  vox.write(Controller::Three, false);
  vox.write(Controller::Four, true);
  const int oldSdaWrites = sdaWrites, oldSclWrites = sclWrites;
  const AtariVox::AudioStats before = vox.audioStats();
  assert(before.queued);

  const uint32_t restored = forward ? Cpu * 5 : 1000;
  setTime(restored);
  vox.resetSpeech(serialLine);
  assert(sdaWrites == oldSdaWrites && sclWrites == oldSclWrites);
  assert(vox.audioStats().queued == 0);
  assert(vox.audioStats().underruns == before.underruns);
  assert(vox.audioStats().overruns == before.overruns);
  assert(vox.audioStats().clipped == before.clipped);
  assert(vox.read(Controller::Two));
  assert(vox.mix(0) == 0);

  AtariVox fresh(Controller::Right, event, Cpu, 20933, AtariVox::Gain3x, mode);
  fresh.advance();
  // A low restored data line is not itself a new start bit.
  setTime(bitCycle(restored, 1));
  vox.write(Controller::One, true);
  fresh.write(Controller::One, true);
  start = restored + Cpu / 25;
  setTime(start);
  vox.advance();
  fresh.advance();
  for (unsigned i = 0; i < 1000; ++i)
  {
    assert(vox.mix(0) == 0);
    assert(fresh.mix(0) == 0);
  }

  start += 100;
  sendByte(vox, start, 128);
  sendByte(fresh, start, 128);
  setTime(start + Cpu / 20);
  vox.advance();
  fresh.advance();
  heard = false;
  for (unsigned i = 0; i < 1000; ++i)
  {
    const int sample = vox.mix(0);
    assert(sample == fresh.mix(0));
    if (sample) heard = true;
  }
  assert(heard);
}

static unsigned deadlineProgress;
static bool deadlineBelowThreshold;
static const unsigned DeadlineTicks = BUS_CLOCK * 90u / 1024u;
static const unsigned DeadlineCallbacks = (DeadlineTicks + 59999) / 60000;

static void deadlineProgressCallback(void*, unsigned, unsigned)
{
  ++deadlineProgress;
  unsigned increment = 60000;
  if (deadlineProgress == DeadlineCallbacks)
    increment = DeadlineTicks - (DeadlineCallbacks - 1) * 60000 - deadlineBelowThreshold;
  else if (deadlineProgress == DeadlineCallbacks + 1) increment = 1;
  TIMER3_DATA += increment;
}
static const char* CacheMD5 = "0123456789abcdef0123456789abcdef";
static unsigned cacheBuilds, cacheLoads;

static void cacheProgress(void* context, unsigned completed, unsigned total)
{
  assert(context && completed <= total);
  const char* label = static_cast<const char*>(context);
  assert(!std::strcmp(label, "Building speech cache...") || !std::strcmp(label, "Loading speech cache..."));
  if (!completed) {
    if (!std::strcmp(label, "Building speech cache...")) ++cacheBuilds;
    else ++cacheLoads;
  }
}

static void checkDiskStartup(const std::vector<uint8_t>& image, const std::string& path)
{
  Event event;
  auto launch = [&](const uint8_t* rom, unsigned size, const char* md5, const std::string& name) {
    return new AtariVox(Controller::Right, event, Cpu, 20933, AtariVox::Gain2x,
        AtariVox::Rate22050, cacheProgress, rom, size, name.c_str(), md5);
  };
  cacheBuilds = cacheLoads = 0;
  AtariVox* vox = launch(image.data(), image.size(), CacheMD5, path);
  assert(vox->hasROMSpeech() && !vox->speechCacheStorageFailed() && cacheBuilds == 2 && !cacheLoads);
  delete vox;

  cacheBuilds = cacheLoads = 0;
  vox = launch(NULL, 0, CacheMD5, path);
  assert(vox->hasROMSpeech() && !vox->speechCacheStorageFailed() && !cacheBuilds && cacheLoads == 1);
  delete vox;

  cacheBuilds = cacheLoads = 0;
  vox = launch(image.data(), image.size(), "fedcba9876543210fedcba9876543210", path);
  assert(vox->hasROMSpeech() && !vox->speechCacheStorageFailed() && cacheBuilds == 2);
  delete vox;

  FILE* truncated = fopen(path.c_str(), "wb");
  assert(truncated && fputs("SJAVCACH", truncated) >= 0 && fclose(truncated) == 0);
  cacheBuilds = cacheLoads = 0;
  vox = launch(image.data(), image.size(), CacheMD5, path);
  assert(vox->hasROMSpeech() && !vox->speechCacheStorageFailed() && cacheBuilds == 2);
  delete vox;

  const std::string missing = path + "/missing.avcache";
  vox = launch(image.data(), image.size(), CacheMD5, missing);
  assert(vox->hasROMSpeech() && vox->speechCacheStorageFailed());
  delete vox;

  const std::string unsupported = path + ".unsupported";
  std::vector<uint8_t> invalid(32768);
  cacheBuilds = cacheLoads = 0;
  vox = launch(invalid.data(), invalid.size(), CacheMD5, unsupported);
  assert(!vox->hasROMSpeech() && !vox->speechCacheStorageFailed());
  assert(!cacheBuilds && !cacheLoads);
  AtariVox realtime(Controller::Right, event, Cpu, 20933);
  setTime(0);
  vox->advance();
  realtime.advance();
  sendByte(*vox, 100, 128);
  sendByte(realtime, 100, 128);
  setTime(Cpu / 20);
  vox->advance();
  realtime.advance();
  bool heard = false;
  for (unsigned i = 0; i < 1000; ++i) {
    const int sample = vox->mix(0);
    assert(sample == realtime.mix(0));
    if (sample) heard = true;
  }
  assert(heard);
  delete vox;
  assert(access(unsupported.c_str(), F_OK) == -1 && errno == ENOENT);
  assert(access((path + ".tmp").c_str(), F_OK) == -1 && errno == ENOENT);
}

static void checkROMSpeech(const char* path, unsigned game = 0)
{
  const bool wizard = game == 1, ruby = game == 2, stratovox = game == 3,
             frantic = game == 4, stratogems = game == 5;
  std::vector<uint8_t> image(32768);
  FILE* input = fopen(path, "rb");
  assert(input && fread(image.data(), 1, image.size(), input) == image.size());
  assert(fgetc(input) == EOF);
  fclose(input);
  std::vector<uint8_t> phrase = {'\\', '0', 'W'};
  unsigned base = wizard ? 0x6000 : 0x1800;
  unsigned low = wizard ? 0x829 : 0x513, high = wizard ? 0x8e6 : 0x586;
  auto appendWord = [&](unsigned index) {
    unsigned q = base + image[base + low + index] +
        256 * (image[base + high + index] - 0xd0);
    if (!wizard) {
      phrase.push_back(31);
      phrase.push_back(22);
    }
    while (image[q] != 255) phrase.push_back(image[q++]);
  };
  if (stratogems) {
    unsigned q = 0x7000 + ((image[0x2f17] & 15) << 8) + image[0x2f27];
    while (q < image.size() && image[q] != 255) phrase.push_back(image[q++]);
    assert(q < image.size());
  } else if (frantic) {
    auto address16 = [&](unsigned at) { return unsigned(image[at]) | unsigned(image[at + 1]) << 8; };
    auto address32 = [&](unsigned at) { return address16(at) | address16(at + 2) << 16; };
    unsigned entry = address32(0x17f8) & ~1u;
    unsigned data = address32(entry + 0x4c);
    unsigned words = address32(data + 64), phrases = address32(data + 56);
    unsigned p = address16(phrases + 2);
    while (image[p] != 255) {
      unsigned q = address16(words + 2 * image[p++]);
      while (image[q] != 255) phrase.push_back(image[q++]);
    }
  } else if (stratovox) {
    unsigned q = 0x5d42;
    while (q < image.size() && image[q] != 255) phrase.push_back(image[q++]);
    assert(q < image.size());
  } else if (ruby) {
    for (unsigned literal : {0x5a68, 0x5a64}) {
      unsigned q = image[literal] | unsigned(image[literal + 1]) << 8;
      while (q < image.size() && image[q] != 255) phrase.push_back(image[q++]);
      assert(q < image.size());
    }
  } else if (wizard) {
    for (unsigned id : {0, 8}) {
      unsigned p = base + image[base + 0xbe0 + 2 * id] +
          256 * (image[base + 0xbe1 + 2 * id] - 0xd0);
      while (image[p] != 255) {
        unsigned token = image[p++];
        if (token < 32) phrase.push_back(token);
        else appendWord(token - 32);
      }
    }
  } else {
    unsigned p = base + image[base + 0x132 + 2];
    for (;;) {
      unsigned word = image[p++];
      appendWord(word & 127);
      if (word & 128) break;
    }
    assert(phrase.size() == 42);
  }
  Event event;
  if (!wizard && !stratovox && !frantic && !stratogems) {
    for (bool below : {false, true}) {
      deadlineProgress = 0;
      deadlineBelowThreshold = below;
#if !ATARIVOX_PROFILE
      const uint16_t savedData = TIMER3_DATA, savedControl = TIMER3_CR;
#endif
      AtariVox timedOut(Controller::Right, event, Cpu, 20933, AtariVox::Gain2x,
          AtariVox::Rate22050, deadlineProgressCallback,
          image.data(), image.size());
      assert(!timedOut.hasROMSpeech() && timedOut.romSpeechTimedOut());
      assert(deadlineProgress == DeadlineCallbacks + below);
#if !ATARIVOX_PROFILE
      assert(TIMER3_DATA == savedData && TIMER3_CR == savedControl);
#endif
    }
  }
  char directory[] = "/tmp/stella-avcache-XXXXXX";
  assert(mkdtemp(directory));
  const std::string cachePath = std::string(directory) + "/game.bin.avcache";
  checkDiskStartup(image, cachePath);
  assert(remove(cachePath.c_str()) == 0);
  bool firstLaunch = true;
  for (AtariVox::SampleRate rate : {AtariVox::Rate22050, AtariVox::Rate11025}) {
    setTime(0);
    cacheBuilds = cacheLoads = 0;
    // The loud rubyQ phrase can legitimately clip at 2x gain.
    AtariVox vox(Controller::Right, event, Cpu, 20933,
        (ruby || stratovox || frantic || stratogems) ? AtariVox::Gain1x : AtariVox::Gain2x,
        rate, cacheProgress, image.data(), image.size(), cachePath.c_str(), CacheMD5);
    assert(vox.hasROMSpeech());
    assert(cacheBuilds == (firstLaunch ? 2u : 0u) && cacheLoads == (firstLaunch ? 0u : 1u));
    firstLaunch = false;
    int sda = sdaWrites, scl = sclWrites;
    vox.write(Controller::Three, false);
    vox.write(Controller::Four, true);
    assert(sdaWrites == sda + 1 && sclWrites == scl + 1);
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
      setTime(0);
      if (repeat) vox.resetSpeech(true);
      vox.advance();
      unsigned sent = 0, output = 0, heard = 0;
      for (unsigned frame = 0; frame < 300; ++frame) {
        uint32_t now = static_cast<uint64_t>(frame) * Cpu / 60;
        setTime(now);
        if (sent < phrase.size() && vox.read(Controller::Two))
          sendByte(vox, now + 100, phrase[sent++]);
        setTime(static_cast<uint64_t>(frame + 1) * Cpu / 60);
        vox.advance();
        output += 20933;
        while (output >= 60) {
          output -= 60;
          if (vox.mix(0)) ++heard;
        }
      }
      assert(sent == phrase.size() && heard && vox.hasROMSpeech());
      const AtariVox::AudioStats stats = vox.audioStats();
      if (stats.underruns || stats.overruns || stats.clipped)
        fprintf(stderr, "ROM game %u audio: underruns=%u overruns=%u clipped=%u\n",
                game, stats.underruns, stats.overruns, stats.clipped);
      assert(!stats.underruns && !stats.overruns && !stats.clipped);
#if ATARIVOX_PROFILE
      const AtariVox::ROMStats diagnostic = vox.takeROMStats();
      assert(diagnostic.synthesis.attached && diagnostic.synthesis.cached &&
             !diagnostic.synthesis.full && !diagnostic.synthesis.misses);
      assert(diagnostic.recentLength == 8 &&
             !std::memcmp(diagnostic.recent, phrase.data() + phrase.size() - 8, 8));
#endif
    }
  }
  assert(remove(cachePath.c_str()) == 0);
  assert(rmdir(directory) == 0);
}

int main(int argc, char** argv)
{
  assert(argc <= 8);
  {
    Event event;
    setTime(0);
    AtariVox unsupported(Controller::Right, event, Cpu, 20933, AtariVox::Gain2x,
        AtariVox::Rate22050);
    assert(!unsupported.hasROMSpeech());
  }
  for (unsigned byte = 0; byte < 256; ++byte)
  {
    checkSerial(Cpu, 100, byte, true);
    checkSerial(1182298, 0xffffff00u, byte, true);
    checkSerial(Cpu, 100, byte, true, 62);
    checkSerial(Cpu, 100, byte, true, 63);
  }
  checkSerial(Cpu, 0, 0x55, false);

  Event event;
  {
    AtariVox vox(Controller::Right, event, Cpu, 20933);
    // The demo first requires READY high, then sends pause commands until it falls.
    // All these bytes arrive before the first pause finishes.
    for (unsigned i = 0; i < SJ_BUFFER_HALF_FULL; ++i)
    {
      setTime(bitCycle(100, i * 10));
      assert(vox.read(Controller::Two));
      sendByte(vox, bitCycle(100, i * 10), 6);
    }
    setTime(bitCycle(100, SJ_BUFFER_HALF_FULL * 10));
    assert(vox.read(Controller::Two));
    sendByte(vox, bitCycle(100, SJ_BUFFER_HALF_FULL * 10), 6);
    setTime(bitCycle(100, (SJ_BUFFER_HALF_FULL + 1) * 10));
    assert(!vox.read(Controller::Two));
    setTime(Cpu * 3);
    vox.advance();
    assert(vox.read(Controller::Two));
  }

  setTime(0);
  AtariVox vox(Controller::Right, event, Cpu, 20933);
  vox.write(Controller::Three, false);
  vox.write(Controller::Four, true);
  assert(sdaWrites == 1 && sclWrites == 1);
  assert(!vox.read(Controller::Three));
  assert(vox.read(Controller::Two));

  // Consecutive 8-N-1 frames, including a stop bit without a later edge.
  for (unsigned i = 0; i < 40; ++i)
    sendByte(vox, bitCycle(100, i * 10), 128);
  setTime(bitCycle(100, 400));
  vox.advance();
  assert(!vox.read(Controller::Two));

  setTime(Cpu / 20);
  vox.advance();
  bool heard = false;
  for (unsigned i = 0; i < 1000; ++i)
    if (vox.mix(0) != 0) heard = true;
  assert(heard);

  // Advancing emulated time drains the SpeakJet even without more pin writes.
  for (unsigned frame = 0; frame < 300; ++frame)
  {
    setTime(gTotalSystemCycles + gSystemCycles + Cpu / 60);
    vox.advance();
    for (unsigned i = 0; i < 350; ++i) vox.mix(0);
  }
  assert(vox.read(Controller::Two));
  for (unsigned rate : {10466, 15700, 20933, 31400, 15775})
  {
    checkRenderGaps(rate);
  }
  const unsigned rates[] = {22050, 44100, 48000, 16000, 11025};
  for (unsigned mode = 0; mode < AtariVox::RateCount; ++mode)
  {
    const AtariVox::SampleRate selected = static_cast<AtariVox::SampleRate>(mode);
    for (unsigned rate : {10466, 15700, 20933, 31400, 15775})
    {
      checkPlaybackClocks(rate, 3, selected);
      checkPlaybackClocks(rate, -3, selected);
    }
    for (unsigned gain = 0; gain < AtariVox::GainCount; ++gain)
      checkSerialPowerReset(static_cast<AtariVox::Gain>(gain), selected, rates[mode]);
    for (bool forward : {false, true})
      for (bool line : {false, true})
        checkRestoreReset(forward, line, selected);
  }
  checkAudioRecovery();
  checkTiaGain();
  if (argc >= 2) checkROMSpeech(argv[1]);
  if (argc >= 3) checkROMSpeech(argv[2], 1);
  if (argc >= 4) checkROMSpeech(argv[3], 2);
  if (argc >= 5) checkROMSpeech(argv[4], 3);
  if (argc >= 6) checkROMSpeech(argv[5], 4);
  if (argc >= 7) checkROMSpeech(argv[6], 4);
  if (argc >= 8) checkROMSpeech(argv[7], 5);
  puts("AtariVox serial, FIFO, EEPROM delegation, rates, gain, restore and clock-drift audio: OK");
  return 0;
}
