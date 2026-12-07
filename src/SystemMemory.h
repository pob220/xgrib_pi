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

#include <cstdint>

namespace xgrib {

/** Available physical RAM, excluding swap. Zero means unavailable. */
std::uint64_t AvailablePhysicalMemoryBytes();

}  // namespace xgrib

#endif
