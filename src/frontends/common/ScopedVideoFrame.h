// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>

#include "core/LinAppleCore.h"
#include "frontends/common/VideoSurface.h"

using VideoFrameAcquire = LinappleStatus (*)(LinappleFrameView*);

// RAII guard pairing a video frame acquire with linapple_video_release_frame.
class ScopedVideoFrame {
 public:
  explicit ScopedVideoFrame(
      VideoFrameAcquire acquire = linapple_video_acquire_frame) noexcept
      : acquired_(acquire(&view_) == linapple_ok) {}

  ScopedVideoFrame(const ScopedVideoFrame&) = delete;
  auto operator=(const ScopedVideoFrame&) -> ScopedVideoFrame& = delete;
  ScopedVideoFrame(ScopedVideoFrame&&) = delete;
  auto operator=(ScopedVideoFrame&&) -> ScopedVideoFrame& = delete;

  ~ScopedVideoFrame() {
    if (acquired_) {
      linapple_video_release_frame();
    }
  }

  auto valid() const noexcept -> bool {
    return acquired_ && view_.pixels != nullptr;
  }

  auto pixels() const noexcept -> const uint32_t* { return view_.pixels; }
  auto view() const noexcept -> const LinappleFrameView& { return view_; }

  auto surface_view() const noexcept -> VideoSurfaceView {
    if (!valid()) {
      return {};
    }
    // VideoSurfaceView carries a single pointer field for both src and dst in
    // video_soft_stretch; this view is passed exclusively as a read-only src.
    // VideoSurfaceView is read-only when passed as src to stretch_blt_surface;
    // its pixels pointer is non-const only because the same struct describes
    // mutable destination surfaces.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* raw = const_cast<uint32_t*>(view_.pixels);
    return {raw, view_.width, view_.height, view_.pitch_bytes, 4};
  }

 private:
  LinappleFrameView view_{};
  bool acquired_ = false;
};

// RAII guard pairing linapple_debug_acquire_frame / release_frame.
class ScopedDebugFrame {
 public:
  ScopedDebugFrame() noexcept {
    acquired_ = (linapple_debug_acquire_frame(&view_) == linapple_ok);
  }

  ScopedDebugFrame(const ScopedDebugFrame&) = delete;
  auto operator=(const ScopedDebugFrame&) -> ScopedDebugFrame& = delete;
  ScopedDebugFrame(ScopedDebugFrame&&) = delete;
  auto operator=(ScopedDebugFrame&&) -> ScopedDebugFrame& = delete;

  ~ScopedDebugFrame() {
    if (acquired_) {
      linapple_debug_release_frame();
    }
  }

  auto valid() const noexcept -> bool {
    return acquired_ && view_.pixels != nullptr;
  }

  auto surface_view() const noexcept -> VideoSurfaceView {
    if (!valid()) {
      return {};
    }
    // VideoSurfaceView is read-only when passed as src to stretch_blt_surface;
    // its pixels pointer is non-const only because the same struct describes
    // mutable destination surfaces.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* raw = const_cast<uint32_t*>(view_.pixels);
    return {raw, view_.width, view_.height, view_.pitch_bytes, 4};
  }

 private:
  LinappleFrameView view_{};
  bool acquired_ = false;
};
