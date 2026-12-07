// Copyright 2020 The ChromiumOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <vector>

#include "cras/src/server/ewma_power.h"

namespace {

const uint8_t* AsBytes(const void* p) {
  return reinterpret_cast<const uint8_t*>(p);
}

float PowerToDbfs(float power) {
  return (power < 1.0e-10f) ? -std::numeric_limits<float>::infinity()
                            : 10.0f * std::log10(power);
}

// Deterministic xorshift64* PRNG with Irwin-Hall normal approximation.
class TestRng {
 public:
  double NextUniform() {
    uint64_t x = state_;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    state_ = x;
    return static_cast<double>((x * 2685821657736338717ULL) >> 11) *
           (1.0 / 9007199254740992.0);
  }

  double NextGauss() {
    double sum = 0.0;
    for (int i = 0; i < 12; i++) {
      sum += NextUniform();
    }
    return sum - 6.0;
  }

 private:
  uint64_t state_ = 0x123456789abcdef0ULL;
};

void WriteLe32(uint8_t* dst, uint32_t value) {
  dst[0] = static_cast<uint8_t>(value & 0xffu);
  dst[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
  dst[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
  dst[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
}

TEST(EWMAPower, RelativePowerValue) {
  struct ewma_power ewma;
  int16_t buf[480];
  float f;
  int i;

  for (i = 0; i < 480; i++) {
    buf[i] = 0x00fe;
  }

  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  EXPECT_EQ(48, ewma.step_fr);

  ewma_power_calculate(&ewma, AsBytes(buf), 1, 480);
  EXPECT_LT(0.0f, ewma.power);

  // After 10ms of silence the power value decreases.
  f = ewma.power;
  for (i = 0; i < 480; i++) {
    buf[i] = 0x00;
  }
  ewma_power_calculate(&ewma, AsBytes(buf), 1, 480);
  EXPECT_LT(ewma.power, f);

  // After 300ms of silence the power value decreases to insignificant low.
  for (i = 0; i < 30; i++) {
    ewma_power_calculate(&ewma, AsBytes(buf), 1, 480);
  }
  EXPECT_LT(ewma.power, 1.0e-10);
}

TEST(EWMAPower, PowerInStereoData) {
  struct ewma_power ewma;
  int16_t buf[960];
  int i;
  float f;

  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);

  for (i = 0; i < 960; i += 2) {
    buf[i] = 0x0;
    buf[i + 1] = 0x00fe;
  }
  ewma_power_calculate(&ewma, AsBytes(buf), 2, 480);
  EXPECT_LT(0.0f, ewma.power);

  // After 10ms of silence the power value decreases.
  f = ewma.power;
  for (i = 0; i < 960; i++) {
    buf[i] = 0x0;
  }
  ewma_power_calculate(&ewma, AsBytes(buf), 2, 480);
  EXPECT_LT(ewma.power, f);

  // After 300ms of silence the power value decreases to insignificant low.
  for (i = 0; i < 30; i++) {
    ewma_power_calculate(&ewma, AsBytes(buf), 2, 480);
  }
  EXPECT_LT(ewma.power, 1.0e-10);

  // Assume the data is silent in the other channel.
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);

  for (i = 0; i < 960; i += 2) {
    buf[i] = 0x0ffe;
    buf[i + 1] = 0x0;
  }
  ewma_power_calculate(&ewma, AsBytes(buf), 2, 480);
  EXPECT_LT(0.0f, ewma.power);
}

TEST(EWMAPower, PowerInAudioArea) {
  struct ewma_power ewma;
  struct cras_audio_area* area = cras_audio_area_create(4);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S16_LE, 48000, 4);
  int8_t layout[CRAS_CH_MAX] = {0, 3, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  int16_t buf[1920];
  int i;
  float f;

  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  for (i = 0; i < 1920; i += 4) {
    buf[i] = 0x0ffe;
    buf[i + 1] = 0x0;
    buf[i + 2] = 0x0;
    buf[i + 3] = 0x0ffe;
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate_area(&ewma, AsBytes(buf), area, 480);
  f = ewma.power;
  EXPECT_LT(0.0f, f);

  /* Change the layout in the same audio area. Expect the power be lower because
   * one of the channel is now silent. */
  layout[CRAS_CH_FR] = 2;
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate_area(&ewma, AsBytes(buf), area, 480);
  EXPECT_GT(f, ewma.power);

  // Change layout to the two silent channels. Expect power is 0.0f.
  layout[CRAS_CH_FL] = 1;
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate_area(&ewma, AsBytes(buf), area, 480);
  EXPECT_EQ(0.0f, ewma.power);

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, S32LEAudioAreaLowLevelNoiseAndSilence) {
  struct ewma_power ewma;
  struct cras_audio_area* area = cras_audio_area_create(4);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S32_LE, 48000, 4);
  // Matches 4-ch DMIC with CaptureChannelMap "0 1 -1 -1" (b/592886351).
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  std::vector<uint8_t> buf(480 * 4 * 4, 0);

  // Digital silence on active channels; full-scale noise on unmapped slots.
  for (size_t f = 0; f < 480; f++) {
    WriteLe32(&buf[(f * 4 + 2) * 4], 0x80000000u);
    WriteLe32(&buf[(f * 4 + 3) * 4], 0x7fffffffu);
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_S32_LE, 48000);
  ewma_power_calculate_area(&ewma, buf.data(), area, 480);
  EXPECT_EQ(0.0f, ewma.power);

  // Low-level -68 dBFS Gaussian noise (full 32-bit and 24-bit left-aligned).
  // Pre-fix code read low 16 bits as int16_t and reported ~-10.8 dBFS.
  const double sigma = std::pow(10.0, -68.0 / 20.0) * 2147483648.0;
  for (uint32_t mask : {0xffffffffu, 0xffffff00u}) {
    TestRng rng;
    ewma_power_init(&ewma, SND_PCM_FORMAT_S32_LE, 48000);
    double sum_db = 0.0;
    for (int iter = 0; iter < 200; iter++) {
      for (size_t f = 0; f < 480; f++) {
        int32_t s0 =
            static_cast<int32_t>(std::llround(rng.NextGauss() * sigma));
        int32_t s1 =
            static_cast<int32_t>(std::llround(rng.NextGauss() * sigma));
        WriteLe32(&buf[(f * 4 + 0) * 4], static_cast<uint32_t>(s0) & mask);
        WriteLe32(&buf[(f * 4 + 1) * 4], static_cast<uint32_t>(s1) & mask);
      }
      ewma_power_calculate_area(&ewma, buf.data(), area, 480);
      if (iter >= 20) {
        sum_db += PowerToDbfs(ewma.power);
      }
    }
    EXPECT_NEAR(sum_db / 180.0, -68.0, 1.5);
  }

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, S32LEFullScaleAndS16Parity) {
  struct ewma_power ewma_s16;
  struct ewma_power ewma_s32;
  struct cras_audio_area* area = cras_audio_area_create(4);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S32_LE, 48000, 4);
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  // INT32_MIN (-2^31) and INT32_MAX (2^31 - 1) must normalize to 1.0f power
  // without signed overflow.
  std::vector<uint8_t> s32_buf(480 * 4 * 4, 0);
  for (size_t f = 0; f < 480; f++) {
    WriteLe32(&s32_buf[(f * 4 + 0) * 4], 0x80000000u);  // INT32_MIN
    WriteLe32(&s32_buf[(f * 4 + 1) * 4], 0x7fffffffu);  // INT32_MAX
  }
  ewma_power_init(&ewma_s32, SND_PCM_FORMAT_S32_LE, 48000);
  ewma_power_calculate_area(&ewma_s32, s32_buf.data(), area, 480);
  EXPECT_FLOAT_EQ(1.0f, ewma_s32.power);

  ewma_power_init(&ewma_s32, SND_PCM_FORMAT_S32_LE, 48000);
  ewma_power_calculate(&ewma_s32, s32_buf.data(), 4, 480);
  EXPECT_FLOAT_EQ(0.5f, ewma_s32.power);

  // Exact parity between S16_LE and left-aligned S32_LE across all channels.
  int16_t s16_buf[480 * 4];
  for (int f = 0; f < 480; f++) {
    int16_t v0 = static_cast<int16_t>(f * 37 - 8000);
    int16_t v1 = static_cast<int16_t>(12345 - f * 19);
    s16_buf[f * 4 + 0] = v0;
    s16_buf[f * 4 + 1] = v1;
    s16_buf[f * 4 + 2] = 0;
    s16_buf[f * 4 + 3] = 0;
    WriteLe32(&s32_buf[(f * 4 + 0) * 4], static_cast<uint32_t>(v0) << 16);
    WriteLe32(&s32_buf[(f * 4 + 1) * 4], static_cast<uint32_t>(v1) << 16);
    WriteLe32(&s32_buf[(f * 4 + 2) * 4], 0);
    WriteLe32(&s32_buf[(f * 4 + 3) * 4], 0);
  }
  ewma_power_init(&ewma_s16, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_init(&ewma_s32, SND_PCM_FORMAT_S32_LE, 48000);
  ewma_power_calculate_area(&ewma_s16, AsBytes(s16_buf), area, 480);
  ewma_power_calculate_area(&ewma_s32, s32_buf.data(), area, 480);
  EXPECT_FLOAT_EQ(ewma_s16.power, ewma_s32.power);

  ewma_power_init(&ewma_s16, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_init(&ewma_s32, SND_PCM_FORMAT_S32_LE, 48000);
  ewma_power_calculate(&ewma_s16, AsBytes(s16_buf), 4, 480);
  ewma_power_calculate(&ewma_s32, s32_buf.data(), 4, 480);
  EXPECT_FLOAT_EQ(ewma_s16.power, ewma_s32.power);

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, S24LEAndS243LEFormats) {
  struct ewma_power ewma;
  struct cras_audio_area* area = cras_audio_area_create(2);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S24_LE, 48000, 2);
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  // Allocate with 1-byte misalignment offset to exercise UBSan safety.
  std::vector<uint8_t> s24_storage(1 + 480 * 2 * 4, 0);
  uint8_t* s24 = s24_storage.data() + 1;
  for (size_t f = 0; f < 480; f++) {
    // ch0 = -2^23 (-1.0) with arbitrary high padding byte 0x5a.
    uint8_t* p0 = &s24[(f * 2 + 0) * 4];
    p0[0] = 0x00;
    p0[1] = 0x00;
    p0[2] = 0x80;
    p0[3] = 0x5a;
    // ch1 = 0 with non-zero high padding byte 0xab (must be ignored).
    uint8_t* p1 = &s24[(f * 2 + 1) * 4];
    p1[0] = 0x00;
    p1[1] = 0x00;
    p1[2] = 0x00;
    p1[3] = 0xab;
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_S24_LE, 48000);
  ewma_power_calculate_area(&ewma, s24, area, 480);
  EXPECT_FLOAT_EQ(0.5f, ewma.power);

  ewma_power_init(&ewma, SND_PCM_FORMAT_S24_LE, 48000);
  ewma_power_calculate(&ewma, s24, 2, 480);
  EXPECT_FLOAT_EQ(0.5f, ewma.power);

  // S24_LE negative -1 (0x00ffffff) and positive max (0x007fffff).
  for (size_t f = 0; f < 480; f++) {
    uint8_t* p0 = &s24[(f * 2 + 0) * 4];
    p0[0] = 0xff;
    p0[1] = 0xff;
    p0[2] = 0xff;
    p0[3] = 0x00;
    uint8_t* p1 = &s24[(f * 2 + 1) * 4];
    p1[0] = 0xff;
    p1[1] = 0xff;
    p1[2] = 0x7f;
    p1[3] = 0xff;
  }
  const float expected_s24 =
      ((-1.0f / 8388608.0f) * (-1.0f / 8388608.0f) +
       (8388607.0f / 8388608.0f) * (8388607.0f / 8388608.0f)) /
      2.0f;
  ewma_power_init(&ewma, SND_PCM_FORMAT_S24_LE, 48000);
  ewma_power_calculate_area(&ewma, s24, area, 480);
  EXPECT_NEAR(expected_s24, ewma.power, 1.0e-6f);

  // Packed 3-byte S24_3LE (also 1-byte misaligned).
  std::vector<uint8_t> s24_3_storage(1 + 480 * 2 * 3, 0);
  uint8_t* s24_3 = s24_3_storage.data() + 1;
  for (size_t f = 0; f < 480; f++) {
    uint8_t* p0 = &s24_3[(f * 2 + 0) * 3];
    p0[0] = 0x00;
    p0[1] = 0x00;
    p0[2] = 0x80;  // -1.0
    uint8_t* p1 = &s24_3[(f * 2 + 1) * 3];
    p1[0] = 0x00;
    p1[1] = 0x00;
    p1[2] = 0x40;  // +0.5
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_S24_3LE, 48000);
  ewma_power_calculate_area(&ewma, s24_3, area, 480);
  EXPECT_FLOAT_EQ(0.625f, ewma.power);

  ewma_power_init(&ewma, SND_PCM_FORMAT_S24_3LE, 48000);
  ewma_power_calculate(&ewma, s24_3, 2, 480);
  EXPECT_FLOAT_EQ(0.625f, ewma.power);

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, U8Format) {
  struct ewma_power ewma;
  std::vector<uint8_t> buf(480 * 2);
  for (size_t f = 0; f < 480; f++) {
    buf[f * 2 + 0] = 0x80;  // 0.0
    buf[f * 2 + 1] = 0x00;  // -1.0
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_U8, 48000);
  ewma_power_calculate(&ewma, buf.data(), 2, 480);
  EXPECT_FLOAT_EQ(0.5f, ewma.power);

  struct cras_audio_area* area = cras_audio_area_create(2);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_U8, 48000, 2);
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);
  ewma_power_init(&ewma, SND_PCM_FORMAT_U8, 48000);
  ewma_power_calculate_area(&ewma, buf.data(), area, 480);
  EXPECT_FLOAT_EQ(0.5f, ewma.power);

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, UnsupportedFormatAndInitReset) {
  struct ewma_power ewma;
  struct cras_audio_area* area = cras_audio_area_create(2);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S16_LE, 48000, 2);
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  // Tiny 1-byte buffer ensures unsupported formats never dereference buf.
  uint8_t tiny[1] = {0xff};
  for (snd_pcm_format_t bad_fmt :
       {SND_PCM_FORMAT_FLOAT_LE, SND_PCM_FORMAT_S16_BE, SND_PCM_FORMAT_S32_BE,
        SND_PCM_FORMAT_S8, SND_PCM_FORMAT_UNKNOWN}) {
    ewma.power = 0.5f;
    ewma_power_init(&ewma, bad_fmt, 48000);
    EXPECT_EQ(0.0f, ewma.power);
    EXPECT_FALSE(ewma.power_set);

    ewma_power_calculate(&ewma, tiny, 2, 480);
    EXPECT_EQ(0.0f, ewma.power);
    EXPECT_FALSE(ewma.power_set);

    ewma_power_calculate_area(&ewma, tiny, area, 480);
    EXPECT_EQ(0.0f, ewma.power);
    EXPECT_FALSE(ewma.power_set);
  }

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

TEST(EWMAPower, FrameCountLoopAndEdgeGuards) {
  struct ewma_power ewma;
  struct cras_audio_area* area = cras_audio_area_create(4);
  struct cras_audio_format* fmt =
      cras_audio_format_create(SND_PCM_FORMAT_S16_LE, 48000, 4);
  int8_t layout[CRAS_CH_MAX] = {0, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, layout);
  cras_audio_area_config_channels(area, fmt);

  // Signal only in frames 120..479 (past the old size/num_channels cutoff).
  std::vector<int16_t> buf(480 * 4, 0);
  for (size_t f = 120; f < 480; f++) {
    buf[f * 4 + 0] = INT16_MIN;
    buf[f * 4 + 1] = INT16_MIN;
  }
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), area, 480);
  EXPECT_GT(ewma.power, 0.0f);

  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate(&ewma, AsBytes(buf.data()), 4, 480);
  EXPECT_GT(ewma.power, 0.0f);

  // All-unmapped area decays prior power toward zero without dividing by zero.
  float prev = ewma.power;
  int8_t empty_layout[CRAS_CH_MAX] = {-1, -1, -1, -1, -1, -1,
                                      -1, -1, -1, -1, -1};
  cras_audio_format_set_channel_layout(fmt, empty_layout);
  cras_audio_area_config_channels(area, fmt);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), area, 480);
  EXPECT_LT(ewma.power, prev);

  // Zero step_fr (rate < 1000), zero size, zero channels, and null pointers
  // must return cleanly instead of hanging or crashing.
  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 500);
  EXPECT_EQ(0u, ewma.step_fr);
  ewma_power_calculate(&ewma, AsBytes(buf.data()), 4, 480);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), area, 480);
  EXPECT_FALSE(ewma.power_set);

  ewma_power_init(&ewma, SND_PCM_FORMAT_S16_LE, 48000);
  ewma_power_calculate(&ewma, nullptr, 4, 480);
  ewma_power_calculate(&ewma, AsBytes(buf.data()), 0, 480);
  ewma_power_calculate(&ewma, AsBytes(buf.data()), 4, 0);
  ewma_power_calculate_area(&ewma, nullptr, area, 480);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), nullptr, 480);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), area, 0);
  struct cras_audio_area* empty_area = cras_audio_area_create(0);
  ewma_power_calculate_area(&ewma, AsBytes(buf.data()), empty_area, 480);
  cras_audio_area_destroy(empty_area);
  EXPECT_FALSE(ewma.power_set);

  cras_audio_format_destroy(fmt);
  cras_audio_area_destroy(area);
}

}  // namespace
