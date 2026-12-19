/*
 * Copyright (C) 2026 xGRIB contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef XGRIB_LAMBERT_GRID_H
#define XGRIB_LAMBERT_GRID_H

#include <array>
#include <cstddef>
#include <memory>
#include <vector>

class GribV2Record;

// The projected source geometry stays private to the reader.
struct LambertGrid {
  int nx{}, ny{};
  double firstLat{}, firstLon{}, latitudeOfSpacing{}, orientation{}, standard1{}, standard2{};
  double dx{}, dy{}, major{}, minor{};
  unsigned scan{}, projection{};
  bool polar{};
  bool operator==(const LambertGrid&) const = default;
};

struct RegularGrid {
  double west{}, south{}, step{};
  int nx{}, ny{};
  std::size_t Count() const { return std::size_t(nx) * ny; }
};

class LambertProjection {
public:
  explicit LambertProjection(const LambertGrid& grid);
  RegularGrid TargetGrid(double step) const;
  const LambertGrid& SourceGrid() const { return source; }
  bool IsValid() const { return valid; }

private:
  friend class LambertMapping;
  double T(double phi) const;
  double Latitude(double x, double y) const;
  double Angle(double x, double y) const;
  std::array<double, 2> Forward(double lon, double lat) const;

  LambertGrid source;
  double centralLon{}, n{}, factor{}, eccentricity{}, x0{}, y0{}, dx{}, dy{};
  bool valid{};
};

class LambertMapping {
public:
  struct Cell {
    int index{-1};
    float u{}, v{};
    // Grid-to-earth rotation at the four bilinear contributors.
    std::array<float, 4> cos{}, sin{};
  };

  LambertMapping(const LambertProjection& projection, const RegularGrid& target);
  bool Convert(GribV2Record& first, GribV2Record* north) const;

private:
  LambertGrid source;
  RegularGrid target;
  std::vector<Cell> cells;
};

#endif
