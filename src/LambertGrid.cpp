/*
 * Copyright (C) 2026 xGRIB contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "LambertGrid.h"

#include "GribDecodeLimits.h"
#include "GribV2Record.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double radians = std::numbers::pi / 180.0;

bool Direction(int type) {
  return type == GRB_WIND_DIR || type == GRB_CUR_DIR || type == GRB_DIR ||
         type == GRB_WVDIR;
}

bool Defined(double value) {
  return std::isfinite(value) && value != GRIB_NOTDEF;
}
}

// Snyder's ellipsoidal Lambert conformal conic, with the cone apex at
// the projected origin. The GRIB first point supplies the grid translation.
LambertProjection::LambertProjection(const LambertGrid& grid) : source(grid) {
  std::size_t count;
  if (!grib_decode::gridSize(grid.nx, grid.ny, count) || grid.scan & 0x0f ||
      (grid.projection & 0x7f) || grid.dx <= 0 || grid.dy <= 0 ||
      grid.major < 6e6 || grid.major > 7e6 || grid.minor > grid.major ||
      grid.minor < 6e6 || std::abs(grid.firstLat) >= 90 || std::abs(grid.latitudeOfSpacing) >= 90 ||
      std::abs(grid.standard1) >= 90 || std::abs(grid.standard2) >= 90)
    return;
  eccentricity = std::sqrt(1 - std::pow(grid.minor / grid.major, 2));
  centralLon = std::remainder(grid.orientation, 360.0);
  const auto m = [this](double phi) {
    return std::cos(phi) / std::sqrt(1 - std::pow(eccentricity * std::sin(phi), 2));
  };
  // Polar stereographic is the pole-tangent limit of the conformal
  // cone. Scale the radius at LaD, where the grid spacing is given.
  const double lad = grid.latitudeOfSpacing * radians;
  const double p1 = grid.polar ? lad : grid.standard1 * radians;
  const double p2 = grid.standard2 * radians;
  const double t1 = T(p1);
  n = grid.polar ? (grid.projection & 0x80 ? -1. : 1.) :
      std::abs(p1 - p2) < 1e-10
          ? std::sin(p1)
          : std::log(m(p1) / m(p2)) / std::log(t1 / T(p2));
  if (!std::isfinite(n) || std::abs(n) < 1e-6 ||
      (n < 0) != bool(grid.projection & 0x80))
    return;
  factor = grid.major * m(p1) / (n * std::pow(t1, n));
  const double scale = n * factor * std::pow(T(lad), n) / (grid.major * m(lad));
  const auto first = Forward(grid.firstLon, grid.firstLat);
  x0 = first[0];
  y0 = first[1];
  dx = (grid.scan & 0x80) ? -grid.dx * scale : grid.dx * scale;
  dy = (grid.scan & 0x40) ? grid.dy * scale : -grid.dy * scale;
  valid = std::isfinite(x0) && std::isfinite(y0);
}

double LambertProjection::T(double phi) const {
  const double es = eccentricity * std::sin(phi);
  return std::tan(std::numbers::pi / 4 - phi / 2) /
         std::pow((1 - es) / (1 + es), eccentricity / 2);
}

std::array<double, 2> LambertProjection::Forward(double lon, double lat) const {
  const double rho = factor * std::pow(T(lat * radians), n);
  const double theta = n * std::remainder(lon - centralLon, 360.0) * radians;
  return {rho * std::sin(theta), -rho * std::cos(theta)};
}

double LambertProjection::Angle(double x, double y) const {
  const double sign = std::copysign(1.0, n);
  return std::atan2(sign * x, -sign * y);
}

double LambertProjection::Latitude(double x, double y) const {
  const double t = std::pow(std::hypot(x, y) / std::abs(factor), 1 / n);
  double phi = std::numbers::pi / 2 - 2 * std::atan(t);
  if (eccentricity) {
    for (int i = 0; i < 12; ++i) {
      const double es = eccentricity * std::sin(phi);
      const double next = std::numbers::pi / 2 -
          2 * std::atan(t * std::pow((1 - es) / (1 + es), eccentricity / 2));
      if (std::abs(next - phi) < 1e-13) break;
      phi = next;
    }
  }
  return phi / radians;
}

RegularGrid LambertProjection::TargetGrid(double step) const {
  if (!valid) return {};
  const double xEnd = x0 + (source.nx - 1) * dx;
  const double yEnd = y0 + (source.ny - 1) * dy;
  const auto [left, right] = std::minmax(x0, xEnd);
  const auto [bottom, top] = std::minmax(y0, yEnd);

  // Limit conversion to domains on the continuous, non-polar branch of
  // the cone. Within that branch longitude extrema occur at the corners.
  if (n > 0 ? top >= 0 : bottom <= 0) return {};
  const std::array<double, 4> longitudes{
      Angle(left, bottom), Angle(right, bottom), Angle(left, top), Angle(right, top)};
  const auto [minTheta, maxTheta] = std::minmax_element(longitudes.begin(), longitudes.end());
  const double lon1 = centralLon + *minTheta / (n * radians);
  const double lon2 = centralLon + *maxTheta / (n * radians);
  const auto [west, east] = std::minmax(lon1, lon2);
  // Keep one continuous longitude interval for the chart and routing
  // consumers. Forward() accepts any equivalent longitude.
  if (east - west >= 360 || std::abs(west - centralLon) >= 180 ||
      std::abs(east - centralLon) >= 180) return {};
  const double shift = west < -180 ? 360. : 0.;

  // Latitude is monotonic in distance to the cone apex. The nearest point
  // can be inside a perimeter edge, as it is on the full HRRR grid.
  const double near = Latitude(std::clamp(0.0, left, right),
                               std::clamp(0.0, bottom, top));
  const double far = Latitude(std::max(std::abs(left), std::abs(right)),
                              std::max(std::abs(bottom), std::abs(top)));
  const int w = std::floor((west + shift) / step), e = std::ceil((east + shift) / step);
  const int s = std::floor(std::min(near, far) / step);
  const int t = std::ceil(std::max(near, far) / step);
  RegularGrid result{w * step, s * step, step, e - w + 1, t - s + 1};
  std::size_t count;
  return grib_decode::gridSize(result.nx, result.ny, count) ? result : RegularGrid{};
}

LambertMapping::LambertMapping(const LambertProjection& p, const RegularGrid& grid)
    : source(p.SourceGrid()), target(grid), cells(grid.Count()) {
  for (int j = 0; j < grid.ny; ++j) {
    for (int i = 0; i < grid.nx; ++i) {
      const auto xy = p.Forward(grid.west + i * grid.step, grid.south + j * grid.step);
      double x = (xy[0] - p.x0) / p.dx, y = (xy[1] - p.y0) / p.dy;
      constexpr double tolerance = 1e-8;
      if (x < -tolerance || y < -tolerance ||
          x > source.nx - 1 + tolerance || y > source.ny - 1 + tolerance)
        continue;
      x = std::clamp(x, 0.0, source.nx - 1.0);
      y = std::clamp(y, 0.0, source.ny - 1.0);
      const int ix = std::min(int(x), source.nx - 2);
      const int iy = std::min(int(y), source.ny - 2);
      auto& cell = cells[std::size_t(j) * grid.nx + i];
      cell.index = iy * source.nx + ix;
      cell.u = x - ix;
      cell.v = y - iy;
      for (int k = 0; k < 4; ++k) {
        const double angle = p.Angle(p.x0 + (ix + k % 2) * p.dx,
                                     p.y0 + (iy + k / 2) * p.dy);
        cell.cos[k] = std::cos(angle);
        cell.sin[k] = std::sin(angle);
      }
    }
  }
}

bool LambertMapping::Convert(GribV2Record& first, GribV2Record* north) const {
  auto output = std::make_unique<double[]>(cells.size());
  std::unique_ptr<double[]> outNorth;
  if (north) outNorth = std::make_unique<double[]>(cells.size());
  const bool rotate = north && first.GridRelative();
  const bool circular = Direction(first.getDataType());
  bool any = false;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    const auto& point = cells[i];
    output[i] = GRIB_NOTDEF;
    if (north) outNorth[i] = GRIB_NOTDEF;
    if (point.index < 0) continue;
    const int x = point.index % source.nx, y = point.index / source.nx;
    if (first.getDataType() == GRB_CRAIN) {
      output[i] = first.getValue(x + (point.u >= 0.5f), y + (point.v >= 0.5f));
      any |= Defined(output[i]);
      continue;
    }
    const double u = point.u, v = point.v;
    const double weights[] = {(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v};
    double a = 0, b = 0;
    bool complete = true;
    for (int k = 0; k < 4; ++k) {
      if (weights[k] == 0) continue;
      const double firstValue = first.getValue(x + k % 2, y + k / 2);
      const double secondValue = north ? north->getValue(x + k % 2, y + k / 2) : 0;
      if (!Defined(firstValue) || !Defined(secondValue)) {
        complete = false;
        break;
      }
      if (rotate) {
        a += weights[k] * (point.cos[k] * firstValue + point.sin[k] * secondValue);
        b += weights[k] * (-point.sin[k] * firstValue + point.cos[k] * secondValue);
      } else if (circular) {
        a += weights[k] * std::cos(firstValue * radians);
        b += weights[k] * std::sin(firstValue * radians);
      } else {
        a += weights[k] * firstValue;
        b += weights[k] * secondValue;
      }
    }
    if (!complete || (circular && std::hypot(a, b) < 1e-9)) continue;
    if (circular) a = std::fmod(std::atan2(b, a) / radians + 360, 360);
    output[i] = a;
    if (north) outNorth[i] = b;
    any = true;
  }
  if (!any) return false;
  first.SetRegularGrid(target, std::move(output));
  if (north) north->SetRegularGrid(target, std::move(outNorth));
  return true;
}
