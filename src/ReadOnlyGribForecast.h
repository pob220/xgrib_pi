// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Keep this versioned interface in sync with Weather Routing's
// ReadOnlyGribForecast.h. The descriptor and its context are valid only
// during the synchronous reply. The provider owns retain and release.
struct ReadOnlyGribForecastLeaseV1 {
  const void* context;
  const void* module_anchor;
  void* (*retain)(const void*) noexcept;
  void (*release)(void*) noexcept;
};

constexpr int kReadOnlyGribForecastVersion = 1;
