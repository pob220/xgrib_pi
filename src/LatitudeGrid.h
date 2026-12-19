/*
 * Copyright (C) 2026 xGRIB contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef XGRIB_LATITUDE_GRID_H
#define XGRIB_LATITUDE_GRID_H

#include <memory>
#include <vector>

// A rectangular Gaussian or axis-aligned Mercator grid. Columns are
// equidistant in longitude, but rows are not equidistant in latitude.
class LatitudeGrid {
public:
  bool Gaussian(unsigned parallels, int rows, bool northward,
                double& first, double& last, double precision = 0.000002);
  // Each PL entry describes a complete parallel, including for a sub-area.
  bool Reduced(const std::vector<unsigned>& pl, int scan, double& west,
               double& east, int& columns);
  std::size_t NativeCount() const { return nativeCount; }
  bool Expand(int columns, int type, std::unique_ptr<double[]>& values) const;
  bool Mercator(double major, double minor, double trueScale, double dx, double dy,
                int columns, int rows, double longitudeSpan,
                double first, double last, double endpointTolerance = 0);
  bool Resample(int columns, int rows, int type, double first, double last,
                std::unique_ptr<double[]>& values, unsigned char* mask,
                bool adjacentI) const;

private:
  struct Row {
    int count;
    double start, stride;
  };
  std::vector<Row> reduced;
  std::size_t nativeCount{};
  bool global{}, alternating{};
  double Latitude(int row) const;
  int n{}, firstRow{}, step{};
  double eccentricity{}, origin{}, increment{};
};

#endif
