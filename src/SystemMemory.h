/***************************************************************************
 * Copyright (C) 2026 OpenCPN contributors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 ***************************************************************************/

#ifndef XGRIB_SYSTEM_MEMORY_H
#define XGRIB_SYSTEM_MEMORY_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace xgrib {

/** Headroom before the next load. Zero indicates an unavailable measurement. */
struct ForecastMemoryHeadroom {
  std::uint64_t physicalBytes{};
  std::uint64_t addressBytes{};
};

struct ForecastLoadLimits {
  std::size_t regularBytes;
  std::size_t lambertBytes;
};

ForecastMemoryHeadroom MeasureForecastMemoryHeadroom();

// Leave half of the measured headroom to OpenCPN, concurrent routes and other
// applications. The OS measurement already accounts for resident forecasts.
// Retained forecasts count explicitly only against the fallback aggregate
// allowance used when a necessary measurement is unavailable.
constexpr std::size_t ForecastLoadBudget(
    ForecastMemoryHeadroom headroom, std::uint64_t retainedBytes,
    bool narrowAddressSpace = sizeof(void*) < 8) {
  constexpr std::uint64_t fallback = 512ull * 1024 * 1024;
  auto budget = headroom.physicalBytes ? headroom.physicalBytes / 2 : fallback;
  if (!headroom.physicalBytes || (narrowAddressSpace && !headroom.addressBytes))
    budget = std::min(budget, fallback - std::min(retainedBytes, fallback));
  if (headroom.addressBytes) budget = std::min(budget, headroom.addressBytes / 2);
  return static_cast<std::size_t>(
      std::min<std::uint64_t>(budget, std::numeric_limits<std::size_t>::max()));
}

constexpr ForecastLoadLimits ForecastLimits(
    ForecastMemoryHeadroom headroom, std::uint64_t retainedBytes,
    bool narrowAddressSpace = sizeof(void*) < 8) {
  const auto lambert = ForecastLoadBudget(headroom, retainedBytes, narrowAddressSpace);
  if (narrowAddressSpace || !headroom.physicalBytes) return {lambert, lambert};

  // Ordinary grids keep their native samples. Their load plan already
  // includes the decoded fields and peak scratch space; reserve a bounded
  // amount for chart/UI work and unrelated allocations during the load.
  constexpr std::uint64_t maxReserve = 128ull * 1024 * 1024;
  const auto available = headroom.addressBytes
      ? std::min(headroom.physicalBytes, headroom.addressBytes)
      : headroom.physicalBytes;
  const auto regular = available - std::min(maxReserve, available - available / 2);
  return {static_cast<std::size_t>(
              std::min<std::uint64_t>(regular, std::numeric_limits<std::size_t>::max())),
          lambert};
}

}  // namespace xgrib

#endif
