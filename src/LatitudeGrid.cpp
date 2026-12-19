/*
 * Copyright (C) 2026 xGRIB contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "LatitudeGrid.h"

#include "GribRecord.h"
#include "GribDecodeLimits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
constexpr double rad = std::numbers::pi / 180;
constexpr int maxParallels = 8192;

// Gaussian latitudes are asin of the roots of P_(2N). Use the Legendre
// recurrence and Newton iteration, starting at the cosine estimate for each
// root. Cache only the requested northern roots and mirror them in the south.
double GaussianLatitude(int n, int row) {
  struct Roots {
    int n{};
    std::array<double, maxParallels> north{};
  };
  static thread_local Roots cache;
  if (cache.n != n) {
    cache.n = n;
    std::fill_n(cache.north.begin(), n, 0.0);
  }
  const int degree = 2 * n;
  const int k = row < n ? row : degree - 1 - row;
  double& lat = cache.north[k];
  if (!lat) {
    double x = std::cos(std::numbers::pi * (k + 0.75) / (degree + 0.5));
    for (int iteration = 0; iteration < 10; ++iteration) {
      double prev = 1, p = x;
      for (int j = 2; j <= degree; ++j) {
        const double next = ((2 * j - 1) * x * p - (j - 1) * prev) / j;
        prev = p;
        p = next;
      }
      const double delta = p * (1 - x * x) / (degree * (prev - x * p));
      x -= delta;
      if (std::abs(delta) < 1e-15) {
        lat = std::asin(x) / rad;
        break;
      }
    }
    if (!lat) return std::numeric_limits<double>::quiet_NaN();
  }
  return row < n ? lat : -lat;
}

double Interpolate(double a, double b, double t, int type) {
  if (t <= 1e-10) return a;
  if (t >= 1 - 1e-10) return b;
  if (type == GRB_CRAIN) return t < 0.5 ? a : b;
  if (a == GRIB_NOTDEF || b == GRIB_NOTDEF ||
      !std::isfinite(a) || !std::isfinite(b)) return GRIB_NOTDEF;
  if (type == GRB_WIND_DIR || type == GRB_CUR_DIR ||
      type == GRB_DIR || type == GRB_WVDIR) {
    const double x = (1 - t) * std::cos(a * rad) + t * std::cos(b * rad);
    const double y = (1 - t) * std::sin(a * rad) + t * std::sin(b * rad);
    if (std::hypot(x, y) < 1e-9) return GRIB_NOTDEF;
    return std::fmod(std::atan2(y, x) / rad + 360, 360);
  }
  return (1 - t) * a + t * b;
}
}  // namespace

bool LatitudeGrid::Gaussian(unsigned parallels, int rows, bool northward,
                            double& first, double& last, double precision) {
  if (!parallels || parallels > maxParallels || rows < 2 ||
      rows > 2 * int(parallels) || std::abs(first) >= 90 || std::abs(last) >= 90)
    return false;
  n = parallels;
  step = northward ? -1 : 1;
  // Locate a crop anywhere within the global 2N rows, then verify both
  // endpoints against the actual roots to within GRIB coordinate rounding.
  firstRow = std::lround((90 - first) * (2 * n + 0.5) / 180 - 0.75);
  const int end = firstRow + (rows - 1) * step;
  if (firstRow < 0 || firstRow >= 2 * n || end < 0 || end >= 2 * n) return false;
  const double a = Latitude(0), b = Latitude(rows - 1);
  if (!std::isfinite(a) || !std::isfinite(b) ||
      std::abs(first - a) > precision || std::abs(last - b) > precision)
    return false;
  first = a;
  last = b;
  return true;
}

bool LatitudeGrid::Reduced(const std::vector<unsigned>& pl, int scan,
                           double& west, double& east, int& columns) {
  if (pl.size() < 2 || pl.size() > 2 * maxParallels || (scan & 0xaf) ||
      std::abs(west) > 360 || std::abs(east) > 360) return false;
  const unsigned widest = *std::max_element(pl.begin(), pl.end());
  if (widest < 2 || widest > GRIB_MAX_GRID_POINTS) return false;
  if (east < west) east += 360;
  if (east <= west || east - west > 360) return false;
  global = west == 0 && std::abs(east + 360.0 / widest - 360) <= 0.000501;
  alternating = scan & 0x10;
  if (global) east = 360 - 360.0 / widest;
  columns = global ? int(widest) : int(std::ceil((east-west) * widest / 360)) + 1;
  std::size_t size;
  if (!grib_decode::gridSize(columns, pl.size(), size)) return false;
  reduced.clear();
  nativeCount = 0;
  for (unsigned total : pl) {
    if (total < 2) return false;
    const double step = 360.0 / total;
    const int a = std::ceil(west / step - 1e-8);
    const int b = std::floor(east / step + 1e-8);
    const int count = global ? int(total) : b - a + 1;
    if (count < 0 || count > columns || count > int(total)) return false;
    reduced.push_back({count, west / step - a, (east - west) / (columns - 1) / step});
    nativeCount += count;
  }
  return nativeCount > 0 && nativeCount <= size;
}

bool LatitudeGrid::Expand(int columns, int type, std::unique_ptr<double[]>& values) const {
  if (reduced.empty()) return true;
  auto out = std::make_unique<double[]>(reduced.size() * columns);
  std::size_t offset = 0;
  for (std::size_t y = 0; y < reduced.size(); ++y) {
    const auto& row = reduced[y];
    const auto sample = [&](int i) {
      if (global && i == row.count) i = 0;
      if (i < 0 || i >= row.count) return double(GRIB_NOTDEF);
      if (alternating && y % 2) i = row.count - 1 - i;
      return values[offset + i];
    };
    for (int x = 0; x < columns; ++x) {
      const double pos = row.start + x * row.stride;
      const int i = std::floor(pos);
      // Regional rows end at different longitudes. Do not extrapolate
      // beyond them or wrap across an unsupplied part of the parallel.
      out[y * columns + x] = !global && (pos < -1e-9 || pos > row.count - 1 + 1e-9)
          ? GRIB_NOTDEF : Interpolate(sample(i), sample(i + 1), pos - i, type);
    }
    offset += row.count;
  }
  values.swap(out);
  return offset == nativeCount;
}

bool LatitudeGrid::Mercator(double major, double minor, double trueScale,
                            double dx, double dy, int columns, int rows,
                            double longitudeSpan, double first, double last,
                            double endpointTolerance) {
  if (major < 6e6 || major > 7e6 || minor < 6e6 || minor > major ||
      std::abs(first) >= 90 || std::abs(last) >= 90 || std::abs(trueScale) >= 90 ||
      first == last || dx <= 0 || dy <= 0 || columns < 2 || rows < 2) return false;
  n = 0;
  eccentricity = std::sqrt(1 - (minor / major) * (minor / major));
  const double es = eccentricity * std::sin(trueScale * rad);
  const double scale = major * std::cos(trueScale * rad) / std::sqrt(1 - es * es);
  const auto northing = [this](double latitude) {
    const double phi = latitude * rad;
    return std::asinh(std::tan(phi)) -
           eccentricity * std::atanh(eccentricity * std::sin(phi));
  };
  origin = northing(first);
  const double span = northing(last) - origin;
  // Grid lengths are in millimetres and endpoints in microdegrees. Bound
  // disagreement by the accumulated rounding of both representations.
  const double polarScale = std::cos(std::max(std::abs(first), std::abs(last)) * rad);
  const double tolerance = scale * rad * 0.000002 + endpointTolerance;
  if (std::abs(scale * longitudeSpan * rad - dx * (columns - 1)) >
          tolerance + columns * 0.001 ||
      std::abs(scale * std::abs(span) - dy * (rows - 1)) >
          tolerance / polarScale + rows * 0.001)
    return false;
  increment = span / (rows - 1);
  return true;
}

double LatitudeGrid::Latitude(int row) const {
  if (n) return GaussianLatitude(n, firstRow + step * row);
  const double y = origin + row * increment;
  double phi = std::atan(std::sinh(y));
  for (int i = 0; eccentricity && i < 12; ++i) {
    const double next = std::atan(std::sinh(
        y + eccentricity * std::atanh(eccentricity * std::sin(phi))));
    if (std::abs(next - phi) < 1e-13) return next / rad;
    phi = next;
  }
  return phi / rad;
}

bool LatitudeGrid::Resample(int columns, int rows, int type, double first,
                            double last, std::unique_ptr<double[]>& values,
                            unsigned char* mask, bool adjacentI) const {
  // Preserve the endpoints, extent, scan direction and number of rows.
  // The decoder already stores the values in row order. The bitmap still
  // uses the original scan order and is private to this field.
  if (rows == 2) return true;
  auto output = std::make_unique<double[]>(std::size_t(columns) * rows);
  int source = 0;
  double a = first, b = Latitude(1);
  for (int y = 0; y < rows; ++y) {
    const double lat = first + (last - first) * y / (rows - 1);
    while (source < rows - 2 && (last > first ? lat > b : lat < b)) {
      ++source;
      a = b;
      b = source == rows - 2 ? last : Latitude(source + 1);
    }
    if (!std::isfinite(b) || (last > first ? b <= a : b >= a)) return false;
    const double t = std::clamp((lat - a) / (b - a), 0.0, 1.0);
    for (int x = 0; x < columns; ++x) {
      const auto i = std::size_t(source) * columns + x;
      const double value = Interpolate(values[i], values[i + columns], t, type);
      const auto j = std::size_t(y) * columns + x;
      output[j] = value;
      if (mask) {
        const auto bit = adjacentI ? j : std::size_t(x) * rows + y;
        const auto flag = 128u >> (bit % 8);
        if (value == GRIB_NOTDEF) mask[bit / 8] &= ~flag;
        else mask[bit / 8] |= flag;
      }
    }
  }
  values.swap(output);
  return true;
}
