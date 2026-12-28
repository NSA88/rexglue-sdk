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

#pragma once

#include <chrono>
#include <rex/audio/downmix.h>
#include "frame_pipe.h"
#include "gap_ramp.h"
#include <memory>

#include <rex/audio/audio_driver.h>
#include <rex/audio/clocked_audio_sink.h>
#include <rex/thread.h>

#include <SDL3/SDL.h>

namespace rex::audio::sdl {

class SDLAudioDriver : public AudioDriver {
 public:
  SDLAudioDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore);
  ~SDLAudioDriver() override;

  bool Initialize();
  void SubmitFrame(uint32_t frame_ptr) override;
  void Shutdown();

 protected:
  bool InitializeDevice();
  static void SDLCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                          int total_amount);

  rex::thread::Semaphore* semaphore_ = nullptr;

  SDL_AudioStream* sdl_stream_ = nullptr;
  bool sdl_initialized_ = false;
  std::unique_ptr<ClockedAudioSink> silent_sink_;
  uint8_t sdl_device_channels_ = 0;
  int stereo_boost_percent_ = 100;

  static const uint32_t frame_frequency_ = 48000;
  static const uint32_t frame_channels_ = 6;
  static const uint32_t channel_samples_ = 256;
  static const uint32_t frame_samples_ = frame_channels_ * channel_samples_;
  static const uint32_t frame_size_ = sizeof(float) * frame_samples_;
  FramePipe pipe_;
  GapRamp ramp_;
  OutputMix output_mix_{};
  uint32_t mix_version_ = 0;
  std::array<float, 6> channel_peak_{};
  uint32_t invalid_samples_ = 0;
  std::atomic<uint32_t> gap_count_{0}, absent_samples_{0}, delivery_errors_{0};
  std::atomic<uint32_t> longest_device_gap_us_{0};
  bool started_ = false, stats_ = false;
  std::chrono::steady_clock::time_point last_submit_{}, last_report_{}, last_callback_{};
  uint32_t submissions_ = 0, loud_ = 0, max_submit_us_ = 0, dropped_ = 0;
  float peak_ = 0;
  void Report(const float* samples);
};

}  // namespace rex::audio::sdl
