#include "../arm9/source/speakjet/speakjetfp.c"
#include <assert.h>
#include <stdio.h>

static void check_rounding(int64_t value)
{
  int64_t expected = value >= 0 ? (value + Q / 2) / Q :
      -((-value + Q / 2) / Q);
  assert(rounded_div(value, Q) == expected);
}

static void test_rounding(void)
{
  const int64_t centres[] = {
    0, Q, -Q, INT32_MAX, INT32_MIN,
    INT64_MAX - 2 * Q, INT64_MIN + 2 * Q
  };
  for (size_t i = 0; i < sizeof centres / sizeof centres[0]; ++i)
    for (int delta = -Q / 2; delta <= Q / 2; ++delta)
      check_rounding(centres[i] + delta);

  uint32_t state = 1;
  for (unsigned i = 0; i < 10000; ++i) {
    state = state * 1664525u + 1013904223u;
    int32_t a = (int32_t)state;
    state = state * 1664525u + 1013904223u;
    check_rounding((int64_t)a * (int32_t)state);
  }
}

static void compare_audio(sj_chip *a, sj_chip *b)
{
  int32_t x[2048], y[2048];
  assert(sj_write_byte(a, 128));
  assert(sj_write_byte(b, 128));
  sj_render_q15(a, x, 2048);
  sj_render_q15(b, y, 2048);
  assert(memcmp(x, y, sizeof x) == 0);
}

static void test_volume_changes(void)
{
  const uint8_t volumes[] = {0, 1, 16, 63, 96, 127, 255};
  for (int mode = SJ_OUTPUT_CLEAN; mode <= SJ_OUTPUT_ATARIVOX; ++mode) {
    for (size_t i = 0; i < sizeof volumes; ++i) {
      sj_chip *queued = sj_new(), *controls = sj_new(), *scp = sj_new();
      assert(queued && controls && scp);
      sj_set_output(queued, mode);
      sj_set_output(controls, mode);
      sj_set_output(scp, mode);
      assert(sj_write(queued, 20, volumes[i]));
      sj_controls c;
      sj_get_controls(controls, &c);
      c.volume = volumes[i];
      sj_set_controls(controls, &c);
      char stream[32];
      snprintf(stream, sizeof stream, "\\07J%uN\\1", volumes[i]);
      for (size_t j = 0; stream[j]; ++j)
        assert(sj_write_byte(scp, (uint8_t)stream[j]));

      compare_audio(queued, controls);
      sj_power_on(controls);
      sj_set_output(controls, mode);
      sj_get_controls(controls, &c);
      c.volume = volumes[i];
      sj_set_controls(controls, &c);
      compare_audio(scp, controls);
      sj_free(queued);
      sj_free(controls);
      sj_free(scp);
    }
  }

  for (unsigned reset = 0; reset < 4; ++reset) {
    sj_chip *chip = sj_new(), *fresh = sj_new();
    assert(chip && fresh);
    sj_controls c;
    sj_get_controls(chip, &c);
    c.volume = 1;
    sj_set_controls(chip, &c);
    switch (reset) {
    case 0: sj_power_on(chip); break;
    case 1: sj_reset(chip); break;
    case 2: assert(sj_write_byte(chip, 31)); break;
    case 3: {
      const char stream[] = "\\0W";
      for (size_t j = 0; j < sizeof stream - 1; ++j)
        assert(sj_write_byte(chip, (uint8_t)stream[j]));
      break;
    }
    }
    compare_audio(chip, fresh);
    sj_free(chip);
    sj_free(fresh);
  }
}

static void check_phase_step(int32_t hz)
{
  uint32_t expected = hz > 0 ?
      (uint32_t)((uint64_t)(uint32_t)hz * 131072u / 8000u) : 0;
  assert(phase_step(hz) == expected);
}

static void test_phase_steps(void)
{
  const int32_t edges[] = {
    INT32_MIN, -1, 0, 1, 124, 125, 126, 8000 * Q, INT32_MAX
  };
  for (size_t i = 0; i < sizeof edges / sizeof edges[0]; ++i)
    check_phase_step(edges[i]);
  uint32_t state = 1;
  for (unsigned i = 0; i < 100000; ++i) {
    state = state * 1664525u + 1013904223u;
    check_phase_step((int32_t)state);
  }
}

static void test_segment_fractions(void)
{
  sj_chip *chip = sj_new();
  assert(chip);
  const int lengths[] = {1, 2, 3, 7, 58, 137, 8026, Q, Q + 1, Q + 2, 40001};
  for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
    const int length = lengths[i];
    for (chip->tick = 0; chip->tick < length; ++chip->tick) {
      int32_t expected = length > 1 ? ratio(chip->tick, length - 1) : Q;
      assert(segment_fraction(chip, length) == expected);
    }
  }
  sj_free(chip);
}

static int32_t reference_noise_band(sj_chip *sj, int32_t centre, int32_t width,
                                    int32_t excitation, int32_t hpcoef)
{
  int32_t x = mulq(width > 10 * Q ? width : 10 * Q, 102944) / CHIP_RATE;
  int32_t r = exp_neg(x);
  uint32_t phase = centre > 0 ?
      (uint32_t)((uint64_t)(uint32_t)centre * 131072u / CHIP_RATE) : 0;
  int32_t c = sin_phase(phase + 0x40000000u);
  int32_t r2 = mulq(r, r);
  int32_t a1 = 2 * mulq(r, c);
  int32_t oneplus = Q + r2;
  int32_t term = mulq(oneplus, oneplus) - 4 * mulq(r2, mulq(c, c));
  if (term < 0) term = 0;
  int32_t power = mulq(Q - r2, ratio(term, oneplus));
  int32_t gain = (int32_t)isqrt64((uint64_t)(power > 0 ? power : 0) * Q);
  int64_t y = (int64_t)gain * excitation +
      rounded_div((int64_t)a1 * sj->nz[0] - (int64_t)r2 * sj->nz[1], Q);
  const int64_t limit = (int64_t)8 * Q * Q;
  if (y > limit) y = limit;
  if (y < -limit) y = -limit;
  sj->nz[1] = sj->nz[0];
  sj->nz[0] = y;
  if (hpcoef) {
    for (int k = 0; k < 2; ++k) {
      int64_t o = rounded_div((int64_t)hpcoef *
          (sj->hp[k * 2 + 1] + y - sj->hp[k * 2]), Q);
      sj->hp[k * 2] = y;
      sj->hp[k * 2 + 1] = o;
      y = o;
    }
  }
  return sat32(rounded_div(y, Q));
}

static void test_noise_coefficients(void)
{
  sj_chip *cached = sj_new(), *reference = sj_new();
  assert(cached && reference);
  const int32_t centres[] = {-1, 0, 80 * Q, 1600 * Q, 3000 * Q, INT32_MAX};
  const int32_t widths[] = {0, 10 * Q, 500 * Q, 4000 * Q};
  uint32_t random = 1;
  for (unsigned run = 0; run < 96; ++run) {
    int32_t centre = centres[run % 6], width = widths[run / 6 % 4];
    for (unsigned i = 0; i < 128; ++i) {
      if ((run & 1) && centre < INT32_MAX - 128) centre += (int)i;
      if (run & 2) width += (int)i;
      int32_t hpcoef = i & 1 ? 29315 : 0;
      random = random * 1664525u + 1013904223u;
      int32_t excitation = (int32_t)(random >> 17) - 16384;
      assert(noise_band(cached, centre, width, excitation, hpcoef) ==
          reference_noise_band(reference, centre, width, excitation, hpcoef));
    }
    if (run % 3 == 0) {
      start_segments(cached);
      start_segments(reference);
    }
    if (run % 5 == 0) {
      sj_power_on(cached);
      sj_power_on(reference);
    }
  }
  sj_free(cached);
  sj_free(reference);
}

static bool reference_hardware_render(sj_chip *sj, int32_t *buf, size_t n)
{
  bool sounding = sj->sounding || sj->count > 0 || scp_audible(sj);
  for (size_t i = 0; i < n; ++i) {
    sj->outpos += CHIP_RATE;
    if (sj->outpos >= sj->output_rate) {
      sj->outpos -= sj->output_rate;
      sj->held = chip_tick(sj);
      sounding = sounding || sj->sounding || sj->count > 0 || scp_audible(sj);
    }
    buf[i] = output_filter(sj, sj->held);
  }
  sj->speaking = sounding;
  return sounding;
}

static void test_settled_silence(uint32_t rate)
{
  sj_chip *fast = sj_new(), *reference = sj_new();
  int32_t *x = malloc(48001 * sizeof *x), *y = malloc(48001 * sizeof *y);
  assert(fast && reference && x && y);
  sj_set_output(fast, SJ_OUTPUT_ATARIVOX);
  sj_set_output(reference, SJ_OUTPUT_ATARIVOX);
  assert(sjfp_set_sample_rate(fast, rate));
  assert(sjfp_set_sample_rate(reference, rate));
  const size_t chunks[] = {0, 1, 5, 64, 2048, 48001};
  for (unsigned stage = 0; stage < 5; ++stage) {
    if (stage == 1 || stage == 2 || stage == 4) {
      if (stage == 4) {
        sj_power_on(fast);
        sj_power_on(reference);
        sj_set_output(fast, SJ_OUTPUT_ATARIVOX);
        sj_set_output(reference, SJ_OUTPUT_ATARIVOX);
        assert(sjfp_set_sample_rate(fast, rate));
        assert(sjfp_set_sample_rate(reference, rate));
      }
      assert(sj_write_byte(fast, stage == 2 ? 192 : 128));
      assert(sj_write_byte(reference, stage == 2 ? 192 : 128));
    }
    if (stage == 3) {
      const char stream[] = "\\01J440N11J31N\\1";
      for (size_t i = 0; i < sizeof stream - 1; ++i) {
        assert(sj_write_byte(fast, (uint8_t)stream[i]));
        assert(sj_write_byte(reference, (uint8_t)stream[i]));
      }
    }
    for (unsigned pass = 0; pass < 2; ++pass) {
      for (size_t i = 0; i < sizeof chunks / sizeof chunks[0]; ++i) {
        size_t n = chunks[i];
        assert(sj_render_q15(fast, x, n) == reference_hardware_render(reference, y, n));
        assert(memcmp(x, y, n * sizeof *x) == 0);
        assert(fast->outpos == reference->outpos);
        assert(fast->hpout == reference->hpout);
        assert(memcmp(fast->z, reference->z, sizeof fast->z) == 0);
      }
    }
  }
  free(x);
  free(y);
  sj_free(fast);
  sj_free(reference);
}

static void test_sample_rate(uint32_t rate)
{
  sj_chip *selected = sj_new(), *original = sj_new();
  assert(selected && original);
  sj_set_output(selected, SJ_OUTPUT_ATARIVOX);
  sj_set_output(original, SJ_OUTPUT_ATARIVOX);
  assert(sjfp_set_sample_rate(selected, rate));
  assert(!sjfp_set_sample_rate(selected, 0));
  assert(!sjfp_set_sample_rate(selected, 8000));
  assert(selected->output_rate == rate);

  unsigned at = 0, reference_at = 0;
  int32_t x = 0, y = 0;
  for (unsigned step = 1; step <= 16; ++step) {
    while (at < rate * step / 2000) {
      x = output_filter(selected, 32767);
      ++at;
    }
    // Align the reference to the time actually rendered at the selected rate.
    unsigned reference_end = ((uint64_t)at * SJ_SAMPLE_RATE + rate / 2) / rate;
    while (reference_at < reference_end) {
      y = output_filter(original, 32767);
      ++reference_at;
    }
    assert(abs(x - y) <= 256);
  }

  for (unsigned i = 0; i < 32; ++i) {
    assert(sj_write_byte(selected, 128 + i));
    assert(sj_write_byte(original, 128 + i));
  }
  int32_t samples[256];
  for (unsigned n = 0; n < rate;) {
    unsigned count = rate - n < 256 ? rate - n : 256;
    sj_render_q15(selected, samples, count);
    n += count;
  }
  for (unsigned n = 0; n < SJ_SAMPLE_RATE;) {
    unsigned count = SJ_SAMPLE_RATE - n < 256 ? SJ_SAMPLE_RATE - n : 256;
    sj_render_q15(original, samples, count);
    n += count;
  }
  assert(selected->outpos == 0);
  assert(selected->head == original->head && selected->count == original->count);
  assert(selected->cur == original->cur && selected->elapsed == original->elapsed);
  assert(selected->rnd == original->rnd);
  assert(memcmp(selected->phase, original->phase, sizeof selected->phase) == 0);

  sj_power_on(selected);
  assert(selected->output_rate == SJ_SAMPLE_RATE);
  sj_free(selected);
  sj_free(original);
}

static unsigned rom_progress_count;
static void test_rom_progress(void* context, unsigned completed, unsigned total)
{
  assert(context == &rom_progress_count);
  assert(total == 115);
  assert(completed == rom_progress_count++);
}

typedef struct rom_abort_test {
  unsigned checks, check_limit, completed, completion_limit;
} rom_abort_test;

static bool test_rom_abort(void* context)
{
  rom_abort_test* test = context;
  return ++test->checks > test->check_limit || test->completed >= test->completion_limit;
}

static void test_abort_progress(void* context, unsigned completed, unsigned total)
{
  rom_abort_test* test = context;
  assert(completed <= total);
  test->completed = completed;
}

static void test_rom_timeout(const uint8_t* image, size_t size, bool wizard)
{
  enum sjfp_rom_result result;
  rom_abort_test immediate = {0, 0, 0, UINT_MAX};
  assert(!sjfp_new_rom_bank_bounded(image, size, &result, test_abort_progress, &immediate,
                                    test_rom_abort, &immediate));
  assert(result == SJFP_ROM_TIMEOUT && immediate.checks == 1 && !immediate.completed);
  if (wizard) {
    rom_abort_test discovery = {0, 10, 0, UINT_MAX};
    assert(!sjfp_new_rom_bank_bounded(image, size, &result, test_abort_progress, &discovery,
                                      test_rom_abort, &discovery));
    assert(result == SJFP_ROM_TIMEOUT && discovery.checks == 11 && !discovery.completed);
  }
  rom_abort_test partial = {0, UINT_MAX, 0, wizard ? 300 : 5};
  assert(!sjfp_new_rom_bank_bounded(image, size, &result, test_abort_progress, &partial,
                                    test_rom_abort, &partial));
  assert(result == SJFP_ROM_TIMEOUT && partial.completed == partial.completion_limit);
}

static sjfp_rom_bank* test_disk_bank(sjfp_rom_bank* original)
{
  const char* md5 = "0123456789abcdef0123456789abcdef";
  FILE* file = tmpfile();
  assert(file && sjfp_save_rom_bank(file, original, md5, NULL, NULL));
  long size = ftell(file);
  assert(size > ROM_DISK_HEADER);
  rewind(file);
  enum sjfp_rom_result result;
  sjfp_rom_bank* loaded = sjfp_load_rom_bank(file, md5, &result, NULL, NULL);
  assert(loaded && result == SJFP_ROM_OK);
  assert(loaded->count == original->count && loaded->capacity == original->capacity &&
         loaded->bytes == original->bytes && loaded->stream_words == original->stream_words);
  size_t first_segment = 0, offset = ROM_DISK_HEADER;
  for (unsigned w = 0; w < loaded->count; ++w) {
    const rom_word *a = &original->words[w], *b = &loaded->words[w];
    assert(a->length == b->length && a->count == b->count && a->needed == b->needed &&
           a->next_variant == b->next_variant && a->sound.length == b->sound.length &&
           a->sound.shift == b->sound.shift);
    assert(!memcmp(a->commands, b->commands, ROM_BYTES));
    assert(rom_controls_equal(&a->initial, &b->initial) &&
           a->initial.pending_code == b->initial.pending_code &&
           rom_controls_equal(&a->controls, &b->controls) &&
           a->controls.pending_code == b->controls.pending_code);
    for (unsigned s = 0; s < a->count; ++s)
      assert(a->segments[s].start == b->segments[s].start &&
             a->segments[s].length == b->segments[s].length &&
             a->segments[s].position == b->segments[s].position);
    if (a->sound.length)
      assert(!memcmp(a->sound.samples, b->sound.samples, a->sound.length * sizeof(int16_t)));
    if (!first_segment && a->count) first_segment = offset + ROM_DISK_WORD;
    offset += ROM_DISK_WORD + 9 * a->count + 2 * a->sound.length;
  }
  assert(offset == (size_t)size && first_segment);
  uint8_t* bytes = malloc(size + 1);
  assert(bytes);
  rewind(file);
  assert(fread(bytes, 1, size, file) == (size_t)size);
  for (unsigned corruption = 0; corruption < 7; ++corruption) {
    FILE* bad = tmpfile();
    assert(bad);
    size_t at = corruption == 0 ? 8 : corruption == 1 ? 16 :
                corruption == 2 ? ROM_DISK_HEADER + 4 :
                corruption == 3 ? first_segment : (size_t)size - 1;
    uint8_t saved = bytes[at];
    uint32_t checksum = rom_get32(bytes + 60);
    if (corruption < 5) bytes[at] ^= corruption == 2 ? 128 : 1;
    if (corruption == 2 || corruption == 3)
      rom_put32(bytes + 60, rom_disk_hash(rom_disk_hash(2166136261u, bytes, 60),
                                         bytes + ROM_DISK_HEADER, size - ROM_DISK_HEADER));
    size_t length = size;
    if (corruption == 5) --length;
    if (corruption == 6) bytes[length++] = 0;
    assert(fwrite(bytes, 1, length, bad) == length);
    rewind(bad);
    assert(!sjfp_load_rom_bank(bad, md5, &result, NULL, NULL));
    assert(result == SJFP_ROM_INVALID_CACHE);
    fclose(bad);
    bytes[at] = saved;
    rom_put32(bytes + 60, checksum);
  }
  FILE* readonly = fopen("/dev/null", "rb");
  assert(readonly && !sjfp_save_rom_bank(readonly, original, md5, NULL, NULL));
  fclose(readonly);
  free(bytes);
  fclose(file);
  sjfp_free_rom_bank(original);
  return loaded;
}

static void test_rom_mode(const char* path)
{
  uint8_t* image = calloc(32768, 1);
  assert(image);
  enum sjfp_rom_result result;
  assert(!sjfp_new_rom_bank(image, 32768, &result, test_rom_progress, &rom_progress_count));
  assert(result == SJFP_ROM_UNSUPPORTED && !rom_progress_count);
  if (!path) { free(image); return; }
  FILE* input = fopen(path, "rb");
  assert(input && fread(image, 1, 32768, input) == 32768);
  assert(fgetc(input) == EOF);
  fclose(input);
  assert(!sjfp_new_rom_bank(image, 32767, &result, test_rom_progress, &rom_progress_count));
  assert(result == SJFP_ROM_UNSUPPORTED && !rom_progress_count);
  uint8_t pointer = image[0x1e62];
  image[0x1e62] = 0;
  assert(!sjfp_new_rom_bank(image, 32768, &result, test_rom_progress, &rom_progress_count));
  assert(result == SJFP_ROM_UNSUPPORTED && !rom_progress_count);
  image[0x1e62] = pointer;
  test_rom_timeout(image, 32768, false);
  sjfp_rom_bank* bank = sjfp_new_rom_bank(image, 32768, &result, test_rom_progress, &rom_progress_count);
  assert(bank && result == SJFP_ROM_OK && bank->count == 115);
  assert(rom_progress_count == 116);
  printf("ROM bank: %zu bytes\n", sjfp_rom_bank_bytes(bank));
  bank = test_disk_bank(bank);
  sj_chip* source = sj_new();
  sj_chip* cached = sj_new();
  assert(source && cached);
  for (unsigned w = 0; w < bank->count; ++w) {
    const rom_word* word = &bank->words[w];
    sj_power_on(source);
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    for (unsigned i = 0; i < word->length; ++i) {
      assert(sj_write_byte(source, word->commands[i]));
      assert(sj_write_byte(cached, word->commands[i]));
    }
    assert(sj_write_byte(source, 31));
    assert(sj_write_byte(cached, 31));
    unsigned tick = 0;
    while (source->count || source->sounding) {
      int32_t expected = synth_tick(source);
      int32_t actual = synth_tick(cached);
      if (tick < word->sound.length) {
        int32_t quantized = word->sound.samples[tick] * (1 << word->sound.shift);
        assert(llabs((int64_t)quantized - expected) < (1 << word->sound.shift));
        if (tick < 32) quantized = (int64_t)quantized * (tick + 1) / 32;
        assert(actual == quantized);
      } else assert(!expected && !actual);
      assert(sj_buffered(source) == sj_buffered(cached));
      assert(sj_buffer_half_full(source) == sj_buffer_half_full(cached));
      assert(!sjfp_rom_mismatch(cached));
      ++tick;
    }
    assert(!cached->sounding && !cached->count);
  }

  /* Slow serial delivery must not consume future commands or invent FIFO
   * bytes, even when a word can be identified from a short prefix. */
  uint64_t cached_ticks = 0, full_ticks = 0;
  for (unsigned w = 1; w < bank->count; ++w) {
    const rom_word* word = &bank->words[w];
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    unsigned sent = 0;
    for (unsigned tick = 0; sent < word->length || cached->count || cached->sounding; ++tick) {
      if (sent < word->length && tick % (CHIP_RATE / 60) == 0)
        assert(sj_write_byte(cached, word->commands[sent++]));
      if (!cached->sounding) next_command(cached);
      if (cached->rom_segment) ++cached_ticks;
      else if (cached->sounding) ++full_ticks;
      int32_t sample = synth_tick(cached);
      (void)sample;
      assert(cached->count <= (int)sent);
      assert(tick < CHIP_RATE * 4);
      assert(!sjfp_rom_mismatch(cached));
    }
  }
  assert(cached_ticks && !full_ticks);
  printf("Slow-delivery ROM ticks: cached=%llu full=%llu\n",
         (unsigned long long)cached_ticks, (unsigned long long)full_ticks);

  bool refined = false;
  for (unsigned w = 1; w < bank->count && !refined; ++w) {
    const rom_word* word = &bank->words[w];
    const rom_segment* first = &word->segments[0];
    if (!word->count || first->length <= 33) continue;
    unsigned prefix = first->position + sj_command_size(word->commands[first->position]);
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    for (unsigned i = 0; i < prefix; ++i) assert(sj_write_byte(cached, word->commands[i]));
    synth_tick(cached);
    assert(cached->rom_segment);
    if (cached->rom_word == word) continue;
    assert(cached->rom_tick == 1);
    int32_t from = cached->rom_last;
    for (unsigned i = prefix; i < word->length; ++i) assert(sj_write_byte(cached, word->commands[i]));
    assert(sj_write_byte(cached, 31));
    assert(cached->rom_word == word && cached->rom_tick == 1);
    assert(cached->count == (int)(word->length + 1 - first->position));
    for (unsigned i = 1; i <= 32; ++i) {
      int32_t expected = word->sound.samples[i] * (1 << word->sound.shift);
      expected = sat32(((int64_t)from * (32 - i) + (int64_t)expected * i) / 32);
      assert(synth_tick(cached) == expected);
    }
    refined = true;

    /* Knowing a compatible word must not invent the rest of its commands. */
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    for (unsigned i = 0; i < prefix; ++i) assert(sj_write_byte(cached, word->commands[i]));
    synth_tick(cached);
    assert(cached->rom_segment);
    while (cached->sounding) synth_tick(cached);
    assert(!cached->count && synth_tick(cached) == 0);
  }
  assert(refined);

  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  const uint8_t unexpected[] = {31, 22, 1, 128};
  for (unsigned i = 0; i < sizeof unexpected; ++i) assert(sj_write_byte(cached, unexpected[i]));
  synth_tick(cached);
  assert(sjfp_rom_mismatch(cached) && !cached->rom_segment);
  while (cached->sounding) synth_tick(cached);
  assert(!cached->count);
  const rom_word* word = &bank->words[2];
  for (unsigned i = 0; i < word->length; ++i) assert(sj_write_byte(cached, word->commands[i]));
  synth_tick(cached);
  assert(cached->rom_segment);
  sj_reset(cached);
  assert(!cached->sounding && !cached->rom_segment && !cached->count);
  for (unsigned i = 0; i < word->length; ++i) assert(sj_write_byte(cached, word->commands[i]));
  synth_tick(cached);
  assert(cached->rom_segment);
  const uint8_t reset[] = {'\\', '0', 'W'};
  for (unsigned i = 0; i < sizeof reset; ++i) assert(sj_write_byte(cached, reset[i]));
  assert(!cached->rom_bank && !cached->rom_segment && !cached->count);
  sjfp_set_rom_bank(cached, bank);
  for (unsigned i = 0; i < word->length; ++i) assert(sj_write_byte(cached, word->commands[i]));
  synth_tick(cached);
  assert(cached->rom_segment);
  const uint8_t hold[] = {'\\', '0', 'S'};
  for (unsigned i = 0; i < sizeof hold; ++i) assert(sj_write_byte(cached, hold[i]));
  while (cached->sounding) synth_tick(cached);
  int buffered = cached->count;
  assert(buffered && synth_tick(cached) == 0 && cached->count == buffered);
  assert(sj_write_byte(cached, 'T'));
  while (cached->count || cached->sounding) synth_tick(cached);
  assert(!cached->count && !cached->sounding);
#if ATARIVOX_PROFILE
  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  for (unsigned i = 0; i < word->length; ++i) assert(sj_write_byte(cached, word->commands[i]));
  synth_tick(cached);
  sjfp_rom_stats diagnostic = sjfp_take_rom_stats(cached);
  assert(diagnostic.attached && diagnostic.cached == 1 && !diagnostic.full && !diagnostic.misses);
  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  for (unsigned i = 0; i < sizeof unexpected; ++i) assert(sj_write_byte(cached, unexpected[i]));
  synth_tick(cached);
  diagnostic = sjfp_take_rom_stats(cached);
  assert(diagnostic.attached && !diagnostic.cached && diagnostic.full == 1 &&
         diagnostic.no_prefix == 1 && diagnostic.misses == 1);
  assert(diagnostic.prefix_length == sizeof unexpected &&
         !memcmp(diagnostic.prefix, unexpected, sizeof unexpected));
  sj_power_on(cached);
  assert(sj_write_byte(cached, 128));
  synth_tick(cached);
  diagnostic = sjfp_take_rom_stats(cached);
  assert(!diagnostic.attached && diagnostic.full == 1 && !diagnostic.cached);
#endif
  sj_free(source);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
  free(image);
}

static void test_wizard_progress(void *context, unsigned completed, unsigned total)
{
  assert(context == &rom_progress_count);
  assert(completed == rom_progress_count++ && completed <= total);
}

static void test_rom_control_scan(void)
{
  rom_word word = {0};
  const uint8_t commands[] = {20, 200, 21, 255, 22, 200, 23, 255,
      7, 14, 26, 3, 0, 128, 8, 15, 26, 2, 129, 22, 90};
  memcpy(word.commands, commands, sizeof commands);
  word.length = sizeof commands;
  sj_chip *fast = sj_new(), *full = sj_new();
  assert(fast && full);
  sj_controls initial, first, end, expected_first = {0}, expected_end = {0};
  sj_get_controls(full, &initial);
  bool sounds, seen = false;
  assert(rom_scan_word(fast, &word, &initial, &first, &end, &sounds));
  for (unsigned at = 0; at < word.length;) {
    uint8_t code = word.commands[at++];
    uint8_t data = sj_command_size(code) == 2 ? word.commands[at++] : 0;
    if (!seen && (code <= 6 || code == 30 || code >= 128)) {
      sj_get_controls(full, &expected_first);
      seen = true;
    }
    assert(sj_write(full, code, data));
    next_command(full);
    if (full->sounding) {
      full->copies = 0;
      finish_sound(full);
    }
  }
  sj_get_controls(full, &expected_end);
  assert(sounds && seen && rom_controls_equal(&first, &expected_first));
  assert(rom_controls_equal(&end, &expected_end));
  sj_free(fast);
  sj_free(full);
}

static void test_rom_preparation_budget(void)
{
  sjfp_rom_bank bank = {0};
  enum sjfp_rom_result result;
  assert(rom_allocate(&bank, 33, &result));
  bank.count = 33;
  bank.words[1].commands[0] = 0;
  bank.words[1].length = 1;
  uint8_t *image = calloc(4096, 1);
  sj_controls *states = malloc(ROM_STATES * sizeof *states);
  sj_chip *source = sj_new();
  assert(image && states && source);
  image[0x200] = 255;
  for (unsigned i = 0; i < 65; ++i) {
    image[0x400 + 2 * i] = 0;
    image[0x401 + 2 * i] = 0xd1;
  }
  rom_layout layout = {0};
  layout.bank = image;
  layout.phrases = image + 0x400;
  layout.phrase_count = 64;
  layout.word_count = 1;
  rom_limits limits = {0};
  assert(64 * 2 * 256 == ROM_PREPARE_STEPS);
  assert(rom_prepare_streams(&bank, source, &layout, states, &limits));
  layout.phrase_count = 65;
  assert(!rom_prepare_streams(&bank, source, &layout, states, &limits));
  free(image);
  free(states);
  free(bank.words);
  sj_free(source);
}

static unsigned test_stream_words(sjfp_rom_bank *bank)
{
  sj_chip *source = sj_new(), *cached = sj_new();
  assert(source && cached);
  unsigned repeated = 0;
  for (unsigned w = 0; w < bank->count; ++w) {
    const rom_word *word = &bank->words[w];
    if (!word->needed) continue;
    sj_power_on(source);
    sj_power_on(cached);
    sj_set_controls(source, &word->initial);
    sj_set_controls(cached, &word->initial);
    sjfp_set_rom_bank(cached, bank);
    for (unsigned i = 0; i < word->length; ++i) {
      assert(sj_write_byte(source, word->commands[i]));
      assert(sj_write_byte(cached, word->commands[i]));
    }
    unsigned tick = 0;
    while (source->count || source->sounding) {
      int32_t expected = synth_tick(source);
      int32_t actual = synth_tick(cached);
      if (tick < word->sound.length) {
        int32_t quantized = word->sound.samples[tick] * (1 << word->sound.shift);
        assert(llabs((int64_t)quantized - expected) < (1 << word->sound.shift));
        if (tick < 32) quantized = (int64_t)quantized * (tick + 1) / 32;
        if (actual != quantized) fprintf(stderr, "Cached word %u tick %u differs\n", w, tick);
        assert(actual == quantized);
      } else assert(!actual && !expected);
      assert(sj_buffered(source) == sj_buffered(cached));
      if (sjfp_rom_mismatch(cached))
        fprintf(stderr, "Cached word %u mismatch at tick %u\n", w, tick);
      assert(!sjfp_rom_mismatch(cached));
      assert(++tick < CHIP_RATE * 4);
    }
    assert(!cached->count && !cached->sounding);
    for (unsigned i = 0; i < word->length;) {
      uint8_t code = word->commands[i++];
      if (code == 26) ++repeated;
      if (sj_command_size(code) == 2) ++i;
    }
  }
  sj_free(source);
  sj_free(cached);
  return repeated;
}

static void test_wizard_mode(const char *path)
{
  uint8_t image[32768];
  FILE *input = fopen(path, "rb");
  assert(input && fread(image, 1, sizeof image, input) == sizeof image);
  assert(fgetc(input) == EOF);
  fclose(input);
  enum sjfp_rom_result result;
  uint8_t pointer = image[0x6173];
  image[0x6173] = 0;
  assert(!sjfp_new_rom_bank(image, sizeof image, &result, NULL, NULL));
  assert(result == SJFP_ROM_UNSUPPORTED);
  image[0x6173] = pointer;
  uint8_t tail = image[0x61be];
  image[0x61be] = 22;
  assert(!sjfp_new_rom_bank(image, sizeof image, &result, NULL, NULL));
  assert(result == SJFP_ROM_UNSUPPORTED);
  image[0x61be] = tail;
  test_rom_timeout(image, sizeof image, true);
  rom_progress_count = 0;
  sjfp_rom_bank *bank = sjfp_new_rom_bank(image, sizeof image, &result,
                                        test_wizard_progress, &rom_progress_count);
  assert(bank && result == SJFP_ROM_OK && bank->stream_words);
  assert(rom_progress_count == bank->count + 1);
  printf("Wizard ROM bank: %zu bytes, %u entries\n", bank->bytes, bank->count);
  bank = test_disk_bank(bank);
  assert(test_stream_words(bank));
  sj_chip *cached = sj_new();
  assert(cached);

  sjfp_rom_bank extracted = {0};
  rom_layout layout = {0};
  assert(rom_extract(image, sizeof image, &extracted, &layout, &result));
  assert(layout.word_count == 189 && layout.phrase_count == 71);
  for (unsigned swap = 0; swap < 2; ++swap) {
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    uint64_t cached_ticks = 0, full_ticks = 0;
    for (unsigned p = 0; p < layout.phrase_count; ++p) {
      uint8_t bytes[2048];
      unsigned length = 0;
      const uint8_t *phrase = layout.bank + rom_address(layout.phrases + 2 * p) - 0xd000;
      while (*phrase != 255) {
        uint8_t token = *phrase++;
        unsigned index = token < 32 ? layout.word_count + token : token - 32u;
        if (token >= 32 && index == 1) index += swap;
        const rom_word *word = &extracted.words[index];
        assert(length + word->length <= sizeof bytes);
        memcpy(bytes + length, word->commands, word->length);
        length += word->length;
      }
      unsigned sent = 0;
      for (unsigned tick = 0; sent < length || cached->count || cached->sounding; ++tick) {
        if (sent < length && tick % (CHIP_RATE / 60) == 0 && !sj_buffer_half_full(cached))
          assert(sj_write_byte(cached, bytes[sent++]));
        if (!cached->sounding) next_command(cached);
        if (cached->rom_segment) ++cached_ticks;
        else if (cached->sounding) ++full_ticks;
        synth_tick(cached);
        if (sjfp_rom_mismatch(cached)) fprintf(stderr, "Wizard phrase %u swap %u misses\n", p, swap);
        assert(!sjfp_rom_mismatch(cached));
        assert(tick < CHIP_RATE * 30);
      }
    }
    printf("Wizard phrase ticks: cached=%llu full=%llu\n",
           (unsigned long long)cached_ticks, (unsigned long long)full_ticks);
    assert(cached_ticks && !full_ticks);
  }
  free(extracted.words);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
}

static void test_ruby_mode(const char *path)
{
  uint8_t image[32768], bad[32768];
  FILE *input = fopen(path, "rb");
  assert(input && fread(image, 1, sizeof image, input) == sizeof image);
  assert(fgetc(input) == EOF);
  fclose(input);
  enum sjfp_rom_result result;
  const unsigned corruptions[] = {0x2f32, 0x5a6a, 0x7f6b};
  for (unsigned i = 0; i < sizeof corruptions / sizeof corruptions[0]; ++i) {
    memcpy(bad, image, sizeof bad);
    bad[corruptions[i]] = i == 0 ? 0 : 128;
    assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
    assert(result == SJFP_ROM_UNSUPPORTED);
  }
  rom_abort_test immediate = {0, 0, 0, UINT_MAX};
  assert(!sjfp_new_rom_bank_bounded(image, sizeof image, &result,
      test_abort_progress, &immediate, test_rom_abort, &immediate));
  assert(result == SJFP_ROM_TIMEOUT && immediate.checks == 1);
  rom_abort_test partial = {0, UINT_MAX, 0, 5};
  assert(!sjfp_new_rom_bank_bounded(image, sizeof image, &result,
      test_abort_progress, &partial, test_rom_abort, &partial));
  assert(result == SJFP_ROM_TIMEOUT && partial.completed == 5);
  sjfp_rom_bank extracted = {0};
  rom_layout layout = {0};
  assert(rom_extract(image, sizeof image, &extracted, &layout, &result));
  assert(extracted.count == 11 && !layout.phrases && extracted.stream_words);
  rom_progress_count = 0;
  sjfp_rom_bank *bank = sjfp_new_rom_bank(image, sizeof image, &result,
      test_wizard_progress, &rom_progress_count);
  assert(bank && result == SJFP_ROM_OK && bank->stream_words);
  assert(rom_progress_count == bank->count + 1 && bank->bytes < 2 * 1024 * 1024);
  printf("rubyQ ROM bank: %zu bytes, %u entries\n", bank->bytes, bank->count);
  bank = test_disk_bank(bank);
  test_stream_words(bank);
  sj_chip *cached = sj_new();
  assert(cached);
  sjfp_set_rom_bank(cached, bank);
  uint64_t cached_ticks = 0, full_ticks = 0;
  /* The queue concatenates two streams. Exercise every pair, carrying controls
   * between phrases, including control-only tails and mid-word suffixes. */
  for (unsigned a = 0; a < extracted.count; ++a) {
    for (unsigned b = 0; b < extracted.count; ++b) {
      uint8_t bytes[64];
      unsigned length = extracted.words[a].length + extracted.words[b].length;
      assert(length <= sizeof bytes);
      memcpy(bytes, extracted.words[a].commands, extracted.words[a].length);
      memcpy(bytes + extracted.words[a].length, extracted.words[b].commands,
             extracted.words[b].length);
      unsigned sent = 0;
      for (unsigned tick = 0; sent < length || cached->count || cached->sounding; ++tick) {
        if (sent < length && tick % (CHIP_RATE / 60) == 0 && !sj_buffer_half_full(cached))
          assert(sj_write_byte(cached, bytes[sent++]));
        if (!cached->sounding) next_command(cached);
        if (cached->rom_segment) ++cached_ticks;
        else if (cached->sounding) ++full_ticks;
        synth_tick(cached);
        if (sjfp_rom_mismatch(cached))
          fprintf(stderr, "rubyQ pair %u/%u misses at tick %u\n", a, b, tick);
        assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 30);
      }
    }
  }
  printf("rubyQ phrase ticks: cached=%llu full=%llu\n",
         (unsigned long long)cached_ticks, (unsigned long long)full_ticks);
  assert(cached_ticks && !full_ticks);
  free(extracted.words);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
}

static void test_stratogems_mode(const char *path)
{
  uint8_t image[32768], bad[32768];
  FILE *input = fopen(path, "rb");
  assert(input && fread(image, 1, sizeof image, input) == sizeof image);
  assert(fgetc(input) == EOF && fclose(input) == 0);
  enum sjfp_rom_result result;
  sjfp_rom_bank extracted = {0};
  rom_layout layout = {0};
  assert(rom_extract(image, sizeof image, &extracted, &layout, &result));
  assert(layout.generated_phrases && layout.phrase_count == 29);
  const unsigned corruptions[] = {0x279c, 0x7fb0, 0x2f03, 0x709a};
  for (unsigned i = 0; i < sizeof corruptions / sizeof corruptions[0]; ++i) {
    memcpy(bad, image, sizeof bad);
    bad[corruptions[i]] = i == 2 ? 0x60 : 0x7f;
    assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
    assert(result == SJFP_ROM_UNSUPPORTED);
  }
  test_rom_timeout(image, sizeof image, false);
  sjfp_rom_bank *bank = sjfp_new_rom_bank(image, sizeof image, &result, NULL, NULL);
  assert(bank && result == SJFP_ROM_OK && bank->stream_words);
  printf("StratO Gems ROM bank: %zu bytes, %u entries\n", bank->bytes, bank->count);
  bank = test_disk_bank(bank);
  test_stream_words(bank);
  sj_chip *full = sj_new(), *cached = sj_new();
  assert(full && cached);
  sjfp_set_rom_bank(cached, bank);
  unsigned addresses[29];
  for (unsigned i = 0; i < 10; ++i)
    addresses[i] = 0x7000 + ((image[0x2f03 + i] & 15) << 8) + image[0x2f0d + i];
  for (unsigned i = 0; i < 16; ++i)
    addresses[10 + i] = 0x7000 + ((image[0x2f17 + i] & 15) << 8) + image[0x2f27 + i];
  addresses[26] = 0x7070;
  addresses[27] = 0x7357;
  addresses[28] = 0x7001;
  uint64_t cached_ticks = 0, full_ticks = 0;
  unsigned max_timing_delta = 0;
  for (unsigned p = 0; p < 29; ++p) {
    unsigned end = addresses[p];
    while (end < sizeof image && image[end] != 255) ++end;
    assert(end < sizeof image);
    unsigned sent = addresses[p], full_end = 0, cached_end = 0;
    for (unsigned tick = 0; sent < end || full->count || full->sounding ||
         cached->count || cached->sounding; ++tick) {
      if (sent < end && tick % (CHIP_RATE / 60) == 0 &&
          !sj_buffer_half_full(full) && !sj_buffer_half_full(cached)) {
        assert(sj_write_byte(full, image[sent]) && sj_write_byte(cached, image[sent]));
        ++sent;
      }
      if (!cached->sounding) next_command(cached);
      if (cached->rom_segment) ++cached_ticks;
      else if (cached->sounding) ++full_ticks;
      synth_tick(full);
      synth_tick(cached);
      if (full->sounding || full->count) full_end = tick + 1;
      if (cached->sounding || cached->count) cached_end = tick + 1;
      if (sjfp_rom_mismatch(cached))
        fprintf(stderr, "StratO Gems phrase %u misses at %u\n", p, tick);
      assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 30);
    }
    unsigned delta = abs((int)full_end - (int)cached_end);
    if (delta > max_timing_delta) max_timing_delta = delta;
  }
  printf("StratO Gems phrase ticks: cached=%llu full=%llu max timing delta=%u\n",
         (unsigned long long)cached_ticks, (unsigned long long)full_ticks, max_timing_delta);
  assert(cached_ticks && !full_ticks && max_timing_delta <= CHIP_RATE / 20);
  uint8_t bytes[2048];
  unsigned length = 0;
  for (unsigned p = 0; p < 29; ++p) {
    unsigned at = addresses[p];
    while (at < sizeof image && image[at] != 255) {
      assert(length < sizeof bytes);
      bytes[length++] = image[at++];
    }
    assert(at < sizeof image);
  }
  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  unsigned sent = 0;
  for (unsigned tick = 0; sent < length || cached->count || cached->sounding; ++tick) {
    if (sent < length && tick % (CHIP_RATE / 60) == 0 && !sj_buffer_half_full(cached))
      assert(sj_write_byte(cached, bytes[sent++]));
    synth_tick(cached);
    if (sjfp_rom_mismatch(cached))
      fprintf(stderr, "StratO Gems continuous playback misses at %u (byte %u)\n", tick, sent);
    assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 180);
  }
  sj_free(full);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
  free(extracted.words);
}

static void test_frantic_mode(const char *path)
{
  uint8_t image[32768], bad[32768];
  FILE *input = fopen(path, "rb");
  assert(input && fread(image, 1, sizeof image, input) == sizeof image);
  assert(fgetc(input) == EOF && fclose(input) == 0);
  enum sjfp_rom_result result;
  sjfp_rom_bank extracted = {0};
  rom_layout layout = {0};
  assert(rom_extract(image, sizeof image, &extracted, &layout, &result));
  assert(extracted.count == 37 && layout.phrase_count == 24 && layout.frantic_phrases);
  const unsigned entry = rom_get32(image + 0x17f8) & ~1u;
  const unsigned data = rom_get32(image + entry + 0x4c);
  const unsigned words = rom_get32(image + data + 64);
  const unsigned phrases = rom_get32(image + data + 56);
  for (unsigned corruption = 0; corruption < 4; ++corruption) {
    memcpy(bad, image, sizeof bad);
    if (corruption == 0) bad[entry] ^= 1;
    if (corruption == 1) bad[words + 2] ^= 1;
    if (corruption == 2) bad[rom_address(image + phrases)] = 38;
    if (corruption == 3) bad[sizeof bad - 1] = 0;
    assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
    assert(result == SJFP_ROM_UNSUPPORTED);
  }
  rom_abort_test immediate = {0, 0, 0, UINT_MAX};
  assert(!sjfp_new_rom_bank_bounded(image, sizeof image, &result,
      test_abort_progress, &immediate, test_rom_abort, &immediate));
  assert(result == SJFP_ROM_TIMEOUT);
  sjfp_rom_bank *bank = sjfp_new_rom_bank(image, sizeof image, &result, NULL, NULL);
  assert(bank && result == SJFP_ROM_OK && bank->stream_words);
  printf("Frantic ROM bank: %zu bytes, %u entries\n", bank->bytes, bank->count);
  bank = test_disk_bank(bank);
  test_stream_words(bank);
  sj_chip *full = sj_new(), *cached = sj_new();
  assert(full && cached);
  uint64_t cached_ticks = 0, full_ticks = 0;
  for (unsigned swap = 0; swap < 4; ++swap) {
    sj_power_on(full);
    sj_power_on(cached);
    sjfp_set_rom_bank(cached, bank);
    for (unsigned p = 0; p < layout.phrase_count; ++p) {
      uint8_t bytes[2048];
      unsigned length = 0;
      const uint8_t *phrase = image + rom_address(layout.phrases + 2 * p);
      while (*phrase != 255) {
        unsigned token = *phrase++;
        const rom_word *word = &extracted.words[token == 37 ? 20 + swap : token];
        assert(length + word->length <= sizeof bytes);
        memcpy(bytes + length, word->commands, word->length);
        length += word->length;
      }
      unsigned sent = 0;
      for (unsigned tick = 0; sent < length || full->count || full->sounding ||
           cached->count || cached->sounding; ++tick) {
        if (sent < length && tick % (CHIP_RATE / 60) == 0 &&
            !sj_buffer_half_full(full) && !sj_buffer_half_full(cached)) {
          assert(sj_write_byte(full, bytes[sent]) && sj_write_byte(cached, bytes[sent]));
          ++sent;
        }
        if (!cached->sounding) next_command(cached);
        if (cached->rom_segment) ++cached_ticks;
        else if (cached->sounding) ++full_ticks;
        synth_tick(full);
        synth_tick(cached);
        if (sjfp_rom_mismatch(cached))
          fprintf(stderr, "Frantic phrase %u choice %u misses at %u\n", p, swap, tick);
        assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 30);
      }
    }
  }
  printf("Frantic phrase ticks: cached=%llu full=%llu\n",
         (unsigned long long)cached_ticks, (unsigned long long)full_ticks);
  assert(cached_ticks && !full_ticks);
  uint8_t bytes[8192];
  unsigned length = 0;
  for (unsigned p = 0; p < layout.phrase_count; ++p) {
    const uint8_t *phrase = image + rom_address(layout.phrases + 2 * p);
    while (*phrase != 255) {
      unsigned token = *phrase++;
      const rom_word *word = &extracted.words[token == 37 ? 20 + p % 4 : token];
      assert(length + word->length <= sizeof bytes);
      memcpy(bytes + length, word->commands, word->length);
      length += word->length;
    }
  }
  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  unsigned sent = 0;
  for (unsigned tick = 0; sent < length || cached->count || cached->sounding; ++tick) {
    if (sent < length && tick % (CHIP_RATE / 60) == 0 && !sj_buffer_half_full(cached))
      assert(sj_write_byte(cached, bytes[sent++]));
    synth_tick(cached);
    assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 180);
  }
  sj_free(full);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
  free(extracted.words);
}

static void test_stratovox_mode(const char *path)
{
  uint8_t image[32768], bad[32768];
  FILE *input = fopen(path, "rb");
  assert(input && fread(image, 1, sizeof image, input) == sizeof image);
  assert(fgetc(input) == EOF && fclose(input) == 0);
  enum sjfp_rom_result result;
  sjfp_rom_bank extracted = {0};
  rom_layout layout = {0};
  assert(rom_extract(image, sizeof image, &extracted, &layout, &result));
  assert(extracted.count == 13 && extracted.stream_words && !layout.phrases);
  memcpy(bad, image, sizeof bad);
  bad[0x5d42] = 0;
  assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
  assert(result == SJFP_ROM_UNSUPPORTED);
  memcpy(bad, image, sizeof bad);
  bad[0x5e3a] = 0;
  assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
  assert(result == SJFP_ROM_UNSUPPORTED);
  memcpy(bad, image, sizeof bad);
  bad[0x69c0] = 0xfb;
  bad[0x69c4] = 0xbf;
  memcpy(bad + 0x6bfb, "\\0RVX", 5);
  assert(!sjfp_new_rom_bank(bad, sizeof bad, &result, NULL, NULL));
  assert(result == SJFP_ROM_UNSUPPORTED);
  rom_abort_test immediate = {0, 0, 0, UINT_MAX};
  assert(!sjfp_new_rom_bank_bounded(image, sizeof image, &result,
      test_abort_progress, &immediate, test_rom_abort, &immediate));
  assert(result == SJFP_ROM_TIMEOUT);
  rom_abort_test partial = {0, UINT_MAX, 0, 5};
  assert(!sjfp_new_rom_bank_bounded(image, sizeof image, &result,
      test_abort_progress, &partial, test_rom_abort, &partial));
  assert(result == SJFP_ROM_TIMEOUT && partial.completed == 5);
  rom_progress_count = 0;
  sjfp_rom_bank *bank = sjfp_new_rom_bank(image, sizeof image, &result,
      test_wizard_progress, &rom_progress_count);
  assert(bank && result == SJFP_ROM_OK && bank->stream_words);
  assert(rom_progress_count == bank->count + 1);
  printf("Stratovox ROM bank: %zu bytes, %u entries\n", bank->bytes, bank->count);
  bank = test_disk_bank(bank);
  test_stream_words(bank);
  sj_chip *full = sj_new(), *cached = sj_new();
  assert(full && cached);
  sjfp_set_rom_bank(cached, bank);
  uint64_t cached_ticks = 0, full_ticks = 0;
  const unsigned phrases[] = {0x4c88, 0x5d42, 0x5d58, 0x5d72, 0x5d8b, 0x5da5,
                              0x5db8, 0x5dc1, 0x5dd4, 0x5df8, 0x5e16, 0x5e3e, 0x5e52};
  for (unsigned w = 0; w < sizeof phrases / sizeof phrases[0]; ++w) {
    unsigned end = phrases[w];
    while (end < sizeof image && image[end] != 255) ++end;
    assert(end < sizeof image);
    unsigned length = end - phrases[w], sent = 0, full_end = 0, cached_end = 0;
    for (unsigned tick = 0; sent < length || full->count || full->sounding ||
         cached->count || cached->sounding; ++tick) {
      if (sent < length && tick % (CHIP_RATE / 60) == 0 &&
          !sj_buffer_half_full(full) && !sj_buffer_half_full(cached)) {
        uint8_t byte = image[phrases[w] + sent];
        assert(sj_write_byte(full, byte) && sj_write_byte(cached, byte));
        ++sent;
      }
      if (!cached->sounding) next_command(cached);
      if (cached->rom_segment) ++cached_ticks;
      else if (cached->sounding) ++full_ticks;
      synth_tick(full);
      synth_tick(cached);
      if (full->sounding || full->count) full_end = tick + 1;
      if (cached->sounding || cached->count) cached_end = tick + 1;
      if (sjfp_rom_mismatch(cached)) fprintf(stderr, "Stratovox phrase %u misses at %u\n", w, tick);
      assert(!sjfp_rom_mismatch(cached) && tick < CHIP_RATE * 30);
    }
    if (full_end)
      assert(cached_end && abs((int)full_end - (int)cached_end) <= CHIP_RATE / 25);
    assert(!cached->count && !cached->sounding);
  }
  printf("Stratovox phrase ticks: cached=%llu full=%llu\n",
         (unsigned long long)cached_ticks, (unsigned long long)full_ticks);
  assert(cached_ticks && !full_ticks);
  sj_power_on(cached);
  sjfp_set_rom_bank(cached, bank);
  unsigned sent = 0, phrase = 0, position = phrases[0];
  for (unsigned tick = 0; tick < CHIP_RATE * 6; ++tick) {
    if (tick % (CHIP_RATE / 60) == 0) {
      if (sent == 25) {
        sent = 0;
        phrase = (phrase + 1) % (sizeof phrases / sizeof phrases[0]);
        position = phrases[phrase];
      }
      if (image[position] != 255 && !sj_buffer_half_full(cached))
        assert(sj_write_byte(cached, image[position++]));
      ++sent;
    }
    synth_tick(cached);
    assert(!sjfp_rom_mismatch(cached));
  }
  sj_free(full);
  sj_free(cached);
  sjfp_free_rom_bank(bank);
  free(extracted.words);
}

int main(int argc, char** argv)
{
  assert(argc <= 8);
  test_rounding();
  test_volume_changes();
  test_phase_steps();
  test_segment_fractions();
  test_noise_coefficients();
  const uint32_t rates[] = {11025, 16000, 22050, 44100, 48000};
  for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; ++i) {
    test_sample_rate(rates[i]);
    test_settled_silence(rates[i]);
  }
  test_rom_control_scan();
  test_rom_preparation_budget();
  test_rom_mode(argc >= 2 ? argv[1] : NULL);
  if (argc >= 3) test_wizard_mode(argv[2]);
  if (argc >= 4) test_ruby_mode(argv[3]);
  if (argc >= 5) test_stratovox_mode(argv[4]);
  if (argc >= 6) test_frantic_mode(argv[5]);
  if (argc >= 7) test_frantic_mode(argv[6]);
  if (argc >= 8) test_stratogems_mode(argv[7]);
  puts("SpeakJet arithmetic, controls, sample rates, filters and settled silence: OK");
  return 0;
}
