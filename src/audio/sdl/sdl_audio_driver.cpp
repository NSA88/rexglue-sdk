/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <array>
#include <cstring>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <string_view>

#include <rex/assert.h>
#include <rex/audio/conversion.h>
#include <rex/audio/downmix.h>
#include <rex/audio/flow.h>
#include <rex/audio/flags.h>
#include <rex/audio/sdl/sdl_audio_driver.h>
#include <rex/audio/stereo_boost.h>
#include <rex/cvar.h>
#include <rex/dbg.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <SDL3/SDL.h>

REXCVAR_DEFINE_BOOL(audio_mute, false, "Audio", "Mute audio output");
REXCVAR_DEFINE_INT32(audio_stereo_boost_percent, 100, "Audio",
                     "Stereo output gain in percent with linked soft peak limiting")
    .range(100, 200)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

// Some endpoints report 5.1 or 7.1 but only play the front pair to the ears
// (a "7.1" USB headset with its virtual surround off, an HDMI TV's own
// speakers). Handing those the 5.1 mix loses centre and rear, so a voice
// behind the camera goes silent. "stereo" folds the mix to two channels on the
// host whatever the endpoint reports; "surround" keeps all six even on a
// stereo endpoint and leaves the downmix to SDL.
REXCVAR_DEFINE_STRING(audio_output_channels, "auto", "Audio",
                      "Output channels: auto (stereo fold on endpoints with 2 channels or "
                      "fewer, 5.1 otherwise), stereo (always fold to 2), surround (always 5.1)")
    .allowed({"auto", "stereo", "surround"})
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace rex::audio::sdl {

SDLAudioDriver::SDLAudioDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore)
    : AudioDriver(memory), semaphore_(semaphore) {}

SDLAudioDriver::~SDLAudioDriver() = default;

bool SDLAudioDriver::Initialize() {
  const char* trace = std::getenv("FABLE2_AUDIO_STATS");
  stats_ = trace && std::string_view(trace) == "1";
  if (stats_)
    flow::enabled.store(true, std::memory_order_relaxed);
  if (InitializeDevice()) return true;
  // Release only this driver's partial SDL resources. Do not switch the global
  // backend: other clients may still have working devices.
  Shutdown();
  silent_sink_ = std::make_unique<ClockedAudioSink>([this] {
    if (!semaphore_->Release(1, nullptr)) {
      REXAPU_WARN("Silent audio: unable to return consumed frame permit");
    }
  });
  if (!silent_sink_->Start()) {
    silent_sink_.reset();
    REXAPU_ERROR("Unable to start silent audio fallback worker");
    return false;
  }
  REXAPU_WARN("Audio device unavailable; using clocked silent output for this client");
  return true;
}

bool SDLAudioDriver::InitializeDevice() {
  // Set audio category for proper OS audio handling
  SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");

  // Set app name for audio device identification
  SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, "rexglue");

  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    REXAPU_ERROR("SDL_InitSubSystem(SDL_INIT_AUDIO) failed: {}", SDL_GetError());
    return false;
  }
  sdl_initialized_ = true;

  SDL_AudioSpec desired_spec = {};
  SDL_AudioSpec obtained_spec = {};
  desired_spec.freq = frame_frequency_;
  desired_spec.format = SDL_AUDIO_F32LE;
  desired_spec.channels = frame_channels_;
  sdl_device_channels_ = frame_channels_;
  sdl_stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired_spec,
                                          SDLCallback, this);
  if (!sdl_stream_) {
    REXAPU_ERROR("SDL_OpenAudioDeviceStream() failed: {}", SDL_GetError());
    return false;
  }

  SDL_AudioDeviceID sdl_device = SDL_GetAudioStreamDevice(sdl_stream_);
  if (!sdl_device) {
    REXAPU_ERROR("SDL_GetAudioStreamDevice() failed: {}", SDL_GetError());
    return false;
  }

  if (!SDL_GetAudioDeviceFormat(sdl_device, &obtained_spec, NULL)) {
    REXAPU_WARN("SDL_GetAudioDeviceFormat() failed: {}", SDL_GetError());
    obtained_spec = desired_spec;
  }

  // A 1-channel device gets the stereo fold too, then SDL collapses to mono.
  // Handing it a 6ch stream instead would use SDL's own downmix.
  // On a wider endpoint SDL only copies 5.1 into its layout (5.1 to 7.1 leaves
  // the side pair silent and folds nothing to the front), so "stereo" is the
  // way to keep centre and rear on an endpoint that only plays the front pair.
  const std::string& output_channels = REXCVAR_GET(audio_output_channels);
  const bool fold_to_stereo = output_channels == "stereo" ||
                              (output_channels != "surround" && obtained_spec.channels <= 2);
  if (fold_to_stereo) {
    SDL_DestroyAudioStream(sdl_stream_);
    sdl_stream_ = nullptr;
    desired_spec.channels = 2;
    sdl_device_channels_ = 2;
    sdl_stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired_spec,
                                            SDLCallback, this);
    if (!sdl_stream_) {
      REXAPU_ERROR("SDL_OpenAudioDeviceStream() stereo fallback failed: {}", SDL_GetError());
      return false;
    }
    sdl_device = SDL_GetAudioStreamDevice(sdl_stream_);
    if (!sdl_device) {
      REXAPU_ERROR("SDL_GetAudioStreamDevice() failed after stereo fallback: {}", SDL_GetError());
      return false;
    }
  }

  // The endpoint layout decides which mix the callback runs, and it is the
  // first thing worth knowing when a report says the balance is wrong on one
  // speaker setup and right on another.
  const char* device_name = SDL_GetAudioDeviceName(sdl_device);
  REXAPU_INFO(
      "audio endpoint '{}': {} ch, {} Hz, format 0x{:04X}; submitting {} ch "
      "(audio_output_channels={})",
      device_name ? device_name : "?", obtained_spec.channels, obtained_spec.freq,
      static_cast<uint32_t>(obtained_spec.format), static_cast<int>(sdl_device_channels_),
      output_channels);

  if (fold_to_stereo) {
    stereo_boost_percent_ = std::clamp(REXCVAR_GET(audio_stereo_boost_percent), 100, 200);
    REXAPU_INFO("Stereo output gain: {}%", stereo_boost_percent_);
  }
  if (!SDL_ResumeAudioDevice(sdl_device)) {
    REXAPU_ERROR("SDL_ResumeAudioDevice() failed: {}", SDL_GetError());
    return false;
  }

  return true;
}

void SDLAudioDriver::SubmitFrame(uint32_t frame_ptr) {
  if (silent_sink_) {
    if (!silent_sink_->Submit()) {
      REXAPU_WARN("Silent audio: frame queue is stopped or full");
    }
    return;
  }
  const auto input_frame = memory_->TranslateVirtual<float*>(frame_ptr);
  // AudioSystem serializes submits for this client. Device consumption uses
  // a separate cache line and releases a permit only for a real consumed frame.
  if (!pipe_.Push(input_frame)) {
    ++dropped_;
    return;
  }
  if (stats_) Report(input_frame);
}

// Output-level probe adapted from Vynx-Velvet/Fable2RE, hooks_audio_trace.cpp
// (4a5de7db), MIT, Copyright (c) 2025 RyzenDew, 2026 Fable2RE contributors.
// Sample the real submitted 6-channel BE mix here. No guest register hook,
// audio dumps or device-thread logging. Separate actual gaps from quiet mix.
void SDLAudioDriver::Report(const float* samples) {
  using namespace std::chrono;
  const auto now = steady_clock::now();
  if (last_submit_ == steady_clock::time_point{}) last_report_ = now;
  else {
    auto t = duration_cast<microseconds>(now - last_submit_).count();
    max_submit_us_ = std::max(max_submit_us_, static_cast<uint32_t>(t));
  }
  last_submit_ = now;
  float peak = 0;
  for (uint32_t i = 0; i < frame_samples_; ++i) {
    uint32_t be;
    std::memcpy(&be, samples + i, sizeof(be));
    const auto value = std::bit_cast<float>(__builtin_bswap32(be));
    if (std::isfinite(value)) {
      auto& channel = channel_peak_[i / channel_samples_];
      peak = std::max(peak, std::fabs(value));
      channel = std::max(channel, std::fabs(value));
    } else {
      ++invalid_samples_;
    }
  }
  peak_ = std::max(peak_, peak);
  loud_ += peak > 1e-4f;
  ++submissions_;
  if (now - last_report_ < seconds(5)) return;
  REXAPU_INFO("[audio-flow] window_ms={} frames={} signal={} peak={:.4f} depth={} "
              "underruns={} missing_ms={:.2f} max_submit_ms={:.2f} max_callback_ms={:.2f} "
              "dropped={} device_errors={}",
              duration_cast<milliseconds>(now - last_report_).count(), submissions_, loud_,
              peak_, pipe_.Depth(), gap_count_.exchange(0), absent_samples_.exchange(0) / 48.0,
              max_submit_us_ / 1000.0, longest_device_gap_us_.exchange(0) / 1000.0,
              dropped_, delivery_errors_.exchange(0));
  REXAPU_INFO(
      "[audio-path] xma_attempts={} split={} decoded={} pcm_blocks={} xma_errors={} "
      "FL={:.5f} FR={:.5f} C={:.5f} LFE={:.5f} BL={:.5f} BR={:.5f} "
      "nonfinite={} sdl_frames={}",
      flow::Take(flow::packets), flow::Take(flow::split), flow::Take(flow::frames),
      flow::Take(flow::blocks), flow::Take(flow::failures), channel_peak_[0], channel_peak_[1],
      channel_peak_[2], channel_peak_[3], channel_peak_[4], channel_peak_[5], invalid_samples_,
      flow::Take(flow::submitted));
  channel_peak_.fill(0);
  invalid_samples_ = 0;
  last_report_ = now;
  max_submit_us_ = submissions_ = loud_ = dropped_ = 0;
  peak_ = 0;
}

void SDLAudioDriver::Shutdown() {
  // Join before the owning AudioSystem destroys this client's semaphore.
  if (silent_sink_) {
    silent_sink_->Stop();
    silent_sink_.reset();
  }
  if (sdl_stream_) {
    SDL_DestroyAudioStream(sdl_stream_);
    sdl_stream_ = nullptr;
  }
  if (sdl_initialized_) {
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    sdl_initialized_ = false;
  }
}

void SDLAudioDriver::SDLCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                                 [[maybe_unused]] int total_amount) {
  SCOPE_profile_cpu_f("apu");
  if (!userdata || !stream) {
    REXAPU_ERROR("SDLAudioDriver::SDLCallback called with nullptr.");
    return;
  }
  const auto driver = static_cast<SDLAudioDriver*>(userdata);
  if (additional_amount <= 0) return;
  if (driver->stats_) {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (driver->last_callback_ != steady_clock::time_point{}) {
      const auto elapsed = static_cast<uint32_t>(
          duration_cast<microseconds>(now - driver->last_callback_).count());
      if (elapsed > driver->longest_device_gap_us_.load(std::memory_order_relaxed))
        driver->longest_device_gap_us_.store(elapsed, std::memory_order_relaxed);
    }
    driver->last_callback_ = now;
  }
  const int ch = driver->sdl_device_channels_;
  const int stride = static_cast<int>(sizeof(float)) * ch;
  const int len = stride * static_cast<int>(channel_samples_);
  alignas(32) float data[frame_samples_];
  const bool mute = REXCVAR_GET(audio_mute);
  TryReadOutputMix(driver->output_mix_, driver->mix_version_);
  const auto& fold = driver->output_mix_.stereo;
  const auto& mix = driver->output_mix_.surround;
  const float gain = driver->output_mix_.gain;
  while (additional_amount > 0) {
    int bytes = len;
    const auto buffer = driver->pipe_.Front();
    if (buffer) {
      if (!mute) {
        if (ch == 2) {
          conversion::sequential_6_BE_to_interleaved_2_LE(data, buffer, channel_samples_, fold, gain);
          BoostStereo(data, channel_samples_, driver->stereo_boost_percent_);
        } else {
          conversion::sequential_6_BE_to_interleaved_6_LE(data, buffer, channel_samples_, mix, gain);
        }
      }
      driver->ramp_.Output(data, channel_samples_, ch, mute);
      driver->started_ = true;
      driver->pipe_.Pop();
      // No more reads from buffer. Let the producer run while SDL enqueues.
      if (!driver->semaphore_->Release(1, nullptr))
        driver->delivery_errors_.fetch_add(1, std::memory_order_relaxed);
    } else {
      const int samples = (std::min(len, additional_amount) + stride - 1) / stride;
      bytes = samples * stride;
      const bool onset = driver->ramp_.Missing(data, samples, ch, mute);
      if (driver->stats_ && driver->started_) {
        if (onset) driver->gap_count_.fetch_add(1, std::memory_order_relaxed);
        driver->absent_samples_.fetch_add(samples, std::memory_order_relaxed);
      }
    }
    if (!SDL_PutAudioStreamData(stream, data, bytes)) {
      driver->delivery_errors_.fetch_add(1, std::memory_order_relaxed);
      break;
    }
    if (buffer && driver->stats_)
      flow::Count(flow::submitted);
    additional_amount -= bytes;
  }
}

}  // namespace rex::audio::sdl
