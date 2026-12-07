/* Copyright 2020 The ChromiumOS Authors
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "cras/src/server/ewma_power.h"

#include <stddef.h>
#include <stdint.h>

#include "cras/src/server/cras_audio_area.h"

// One sample per 1ms.
#define EWMA_SAMPLE_RATE 1000

/* Smooth factor for EWMA, 1 - expf(-1.0/(rate * 0.01))
 * where the 0.01 corresponds to 10ms interval that is chosen and
 * being used in Chrome for a long time.
 * Here the |rate| is set to the down sampled EWMA_SAMPLE_RATE and
 * whenever it changes the calculated |smooth_factor| should be updated
 * accordingly.
 */
const static float smooth_factor = 0.095;

static size_t format_sample_bytes(snd_pcm_format_t fmt) {
  switch (fmt) {
    case SND_PCM_FORMAT_U8:
      return 1;
    case SND_PCM_FORMAT_S16_LE:
      return 2;
    case SND_PCM_FORMAT_S24_3LE:
      return 3;
    case SND_PCM_FORMAT_S24_LE:
    case SND_PCM_FORMAT_S32_LE:
      return 4;
    default:
      return 0;
  }
}

static float read_sample_as_float(snd_pcm_format_t fmt, const uint8_t* p) {
  switch (fmt) {
    case SND_PCM_FORMAT_U8:
      return ((int)p[0] - 128) / 128.0f;
    case SND_PCM_FORMAT_S16_LE: {
      uint16_t raw = (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
      return (int16_t)raw / 32768.0f;
    }
    case SND_PCM_FORMAT_S24_3LE:
    case SND_PCM_FORMAT_S24_LE: {
      /* Low 3 bytes hold signed 24-bit little-endian payload (for S24_LE the
       * high padding byte is ignored). Place in the upper 3 bytes of uint32_t
       * to align the sign bit at bit 31 without signed left-shift UB. */
      uint32_t raw = ((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 24);
      return (int32_t)raw / 2147483648.0f;
    }
    case SND_PCM_FORMAT_S32_LE: {
      uint32_t raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
      return (int32_t)raw / 2147483648.0f;
    }
    default:
      return 0.0f;
  }
}

static void ewma_power_update(struct ewma_power* ewma, float power) {
  if (!ewma->power_set) {
    ewma->power = power;
    ewma->power_set = 1;
  } else {
    ewma->power = smooth_factor * power + (1 - smooth_factor) * ewma->power;
  }
}

void ewma_power_disable(struct ewma_power* ewma) {
  ewma->enabled = 0;
}

void ewma_power_init(struct ewma_power* ewma,
                     snd_pcm_format_t fmt,
                     unsigned int rate) {
  ewma->enabled = 1;
  ewma->fmt = fmt;
  ewma->power = 0.0f;
  ewma->power_set = 0;
  ewma->step_fr = rate / EWMA_SAMPLE_RATE;
}

void ewma_power_calculate(struct ewma_power* ewma,
                          const uint8_t* buf,
                          unsigned int channels,
                          unsigned int size) {
  if (!ewma->enabled || !buf || !channels || !ewma->step_fr) {
    return;
  }
  const size_t sample_bytes = format_sample_bytes(ewma->fmt);
  if (sample_bytes == 0) {
    return;
  }
  const size_t frame_bytes = sample_bytes * channels;
  for (size_t fr = 0; fr < size; fr += ewma->step_fr) {
    const uint8_t* frame = buf + fr * frame_bytes;
    float power = 0.0f;
    for (unsigned int ch = 0; ch < channels; ch++) {
      float f = read_sample_as_float(ewma->fmt, frame + ch * sample_bytes);
      power += f * f;
    }
    ewma_power_update(ewma, power / channels);
  }
}

void ewma_power_calculate_area(struct ewma_power* ewma,
                               const uint8_t* buf,
                               struct cras_audio_area* area,
                               unsigned int size) {
  if (!ewma->enabled || !buf || !area || !area->num_channels ||
      !ewma->step_fr) {
    return;
  }
  const size_t sample_bytes = format_sample_bytes(ewma->fmt);
  if (sample_bytes == 0) {
    return;
  }
  unsigned int active_channels = 0;
  for (unsigned int ch = 0; ch < area->num_channels; ch++) {
    if (area->channels[ch].ch_set != 0) {
      active_channels++;
    }
  }
  const size_t frame_bytes = sample_bytes * area->num_channels;
  for (size_t fr = 0; fr < size; fr += ewma->step_fr) {
    const uint8_t* frame = buf + fr * frame_bytes;
    float power = 0.0f;
    if (active_channels > 0) {
      for (unsigned int ch = 0; ch < area->num_channels; ch++) {
        if (area->channels[ch].ch_set == 0) {
          continue;
        }
        float f = read_sample_as_float(ewma->fmt, frame + ch * sample_bytes);
        power += f * f;
      }
      power /= active_channels;
    }
    ewma_power_update(ewma, power);
  }
}
