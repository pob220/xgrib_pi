#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>

#include <wx/string.h>
#include <jasper/jasper.h>

#include "GribReader.h"
#include "GribRecordSet.h"
#include "GribVectorPolicy.h"
#include "GribV2Record.h"
#include "LatitudeGrid.h"
#include "LambertGrid.h"

namespace {

class InterpolationFixtureRecord : public GribRecord {
public:
  InterpolationFixtureRecord(double spacing, double u, double origin = 0.0) {
    ok = true;
    knownData = true;
    hasBMS = false;
    BMSbits = nullptr;
    isAdjacentI = true;
    Lo1 = La1 = origin;
    Lo2 = La2 = origin + 1.0;
    lonMin = latMin = origin;
    lonMax = latMax = origin + 1.0;
    Di = Dj = spacing;
    Ni = Nj = static_cast<zuint>(std::lround(1.0 / spacing)) + 1;
    data = new double[Ni * Nj];
    std::fill(data, data + Ni * Nj, u);
  }
};

class DatelineFixtureRecord : public GribRecord {
public:
  DatelineFixtureRecord(double west, double east, double value, double spacing=.25) {
    ok = knownData = true; hasBMS = false; BMSbits = nullptr; isAdjacentI = true;
    Lo1 = lonMin = west; Lo2 = lonMax = east;
    La1 = latMin = -1; La2 = latMax = 1; Di = Dj = spacing;
    Ni = static_cast<zuint>(std::lround((east-west)/Di))+1;
    Nj = static_cast<zuint>(std::lround(2/spacing))+1;
    data = new double[Ni*Nj]; std::fill(data,data+Ni*Nj,value);
  }
};

void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  std::exit(1);
}

class JasperRuntime {
public:
  JasperRuntime() {
#if defined(JAS_VERSION_MAJOR) && JAS_VERSION_MAJOR >= 2
    jas_conf_clear();
    jas_conf_set_max_mem_usage(256u * 1024u * 1024u);
    Expect(jas_init_library() == 0, "JasPer library initialization");
    Expect(jas_init_thread() == 0, "JasPer thread initialization");
#else
    Expect(jas_init() == 0, "legacy JasPer initialization");
#endif
  }
  ~JasperRuntime() {
#if defined(JAS_VERSION_MAJOR) && JAS_VERSION_MAJOR >= 2
    jas_cleanup_thread();
    jas_cleanup_library();
#else
    jas_cleanup();
#endif
  }
};

double NormalizeLongitude(double value) {
  double normalized = std::fmod(value + 180.0, 360.0);
  if (normalized < 0.0) normalized += 360.0;
  return normalized - 180.0;
}

void TestMixedLatitudeScan(const wxString& path) {
  GribReader reader(path);
  Expect(reader.isOk() && reader.getNumberOfDates() == 2 &&
             reader.getTotalNumberOfGribRecords() == 6,
         "mixed-scan forecast exposes all six fields");
  const auto& dates = reader.getListDates();
  const auto first = *dates.begin(), second = *dates.rbegin();
  Expect(second - first == 6 * 3600, "scan change across six forecast hours");
  const auto check = [](const GribRecord* record, int step) {
    Expect(record && record->getNi() == 3 && record->getNj() == 4,
           "mixed-scan grid dimensions");
    Expect(record->getY(0) == 30 && record->getY(3) == 33,
           "latitude scan normalized at load");
    for (int row = 0; row < 4; ++row) {
      for (int column = 0; column < 3; ++column) {
        const bool missing = (row == 2 && column == 1) || (row == 3 && column == 0);
        Expect(record->hasValue(column, row) == !missing,
               "bitmap follows the physical grid point in both scan layouts");
        const double expected = missing ? GRIB_NOTDEF :
            record->getDataType() == GRB_PRESSURE ? 101000 + 10 * row + column + 120 * step :
            record->getDataType() == GRB_WIND_VX ? 8 + row + column + 4 * step : 0;
        Expect(std::abs(record->getValue(column, row) - expected) < 1e-8,
               "scan normalization preserves values at every coordinate");
      }
    }
  };
  const auto wind = [&](int field, time_t time) {
    return reader.getGribRecord(field, LV_ABOV_GND, 10, time);
  };
  const auto pressure = [&](time_t time) {
    return reader.getGribRecord(GRB_PRESSURE, LV_MSL, 0, time);
  };
  for (int step = 0; step < 2; ++step) {
    const auto time = step == 0 ? first : second;
    check(wind(GRB_WIND_VX, time), step);
    check(wind(GRB_WIND_VY, time), step);
    check(pressure(time), step);
  }
  GribRecord* v = nullptr;
  const std::unique_ptr<GribRecord> u(GribRecord::Interpolated2DRecord(
      v, *wind(GRB_WIND_VX, first), *wind(GRB_WIND_VY, first),
      *wind(GRB_WIND_VX, second), *wind(GRB_WIND_VY, second), 0.5));
  const std::unique_ptr<GribRecord> north(v);
  Expect(u && north && u->getValue(2, 0) == 12 && north->getValue(2, 0) == 0,
         "intermediate wind across the latitude scan change");
  const std::unique_ptr<GribRecord> msl(
      GribRecord::InterpolatedRecord(*pressure(first), *pressure(second), 0.5));
  Expect(msl && msl->getValue(2, 1) == 101072 && !msl->hasValue(1, 2),
         "intermediate pressure and missing cell across the latitude scan change");
}

void TestLambert(const wxString& path, bool multiTime) {
  constexpr std::size_t mib = 1024 * 1024;
  constexpr std::size_t budget = 512 * mib;
  wxArrayString files;
  files.Add(path);
  const auto checkGrid = [&](GribReader& reader, double expectedStep,
                             double expectedU, double expectedV, bool coarsened) {
    Expect(reader.isOk(), reader.LoadError().utf8_str());
    Expect(reader.getNumberOfDates() == (multiTime ? 48 : 1), "complete HRRR times");
    Expect(reader.getTotalNumberOfGribRecords() == (multiTime ? 192 : 2),
           "complete HRRR fields");
    constexpr time_t firstTime = 1796605200;  // 2026-12-07 01:00 UTC
    time_t expectedTime = firstTime;
    for (const auto date : reader.getListDates()) {
      Expect(date == expectedTime, "expected HRRR valid time");
      expectedTime += 3600;
      const auto* u = reader.getGribRecord(GRB_WIND_VX, LV_ABOV_GND, 10, date);
      const auto* v = reader.getGribRecord(GRB_WIND_VY, LV_ABOV_GND, 10, date);
      Expect(u && v, "paired wind at every forecast time");
      Expect(std::abs(u->getDi() - expectedStep) < 1e-9 &&
                 std::abs(u->getDj() - expectedStep) < 1e-9 &&
                 u->getDi() == v->getDi() && u->getDj() == v->getDj(), "selected spacing tier");
      const double east = u->getInterpolatedValue(-71, 41);
      const double north = v->getInterpolatedValue(-71, 41);
      Expect(std::isfinite(east) && east != GRIB_NOTDEF &&
                 std::isfinite(north) && north != GRIB_NOTDEF, "wind at 41 N 71 W");
      if (date == firstTime)
        Expect(std::abs(east - expectedU) < 0.01 && std::abs(north - expectedV) < 0.01,
               "expected earth-relative wind at the selected spacing");
      Expect(u->getInterpolatedValue(-128, 24) == GRIB_NOTDEF &&
                 v->getInterpolatedValue(-128, 24) == GRIB_NOTDEF, "outside-footprint wind mask");
      if (multiTime) {
        const auto* gust = reader.getGribRecord(GRB_WIND_GUST, LV_GND_SURF, 0, date);
        const auto* pressure = reader.getGribRecord(GRB_PRESSURE, LV_MSL, 0, date);
        Expect(gust && gust->getInterpolatedValue(-71, 41) > 0, "gust at every forecast time");
        Expect(pressure && pressure->getInterpolatedValue(-71, 41) > 90000,
               "mean sea-level pressure at every forecast time");
      }
    }
    Expect(reader.GridDetails().Contains("resampled") &&
               reader.GridDetails().Contains("required a coarser grid") == coarsened,
           "grid details disclose when available memory forced coarsening");
    std::cout << "verified " << reader.getNumberOfDates() << " times and "
              << reader.getTotalNumberOfGribRecords() << " fields at " << expectedStep
              << " degrees, first wind U=" << expectedU << " V=" << expectedV << '\n';
  };
  if (multiTime) {
    GribReader reader;
    reader.OpenFiles(files, budget, false);
    checkGrid(reader, 0.12, -5.7588, 6.12776, false);
  } else {
    struct BudgetCase { std::size_t allowance; double step, u, v; };
    for (const auto& test : {BudgetCase{197, 0.03, -5.91746, 6.28146},
                            BudgetCase{120, 0.06, -5.91677, 6.22243},
                            BudgetCase{80, 0.12, -5.7588, 6.12776}}) {
      GribReader reader;
      reader.OpenFiles(files, test.allowance * mib, false);
      checkGrid(reader, test.step, test.u, test.v, test.step > 0.03);
      Expect(reader.PlannedPeakBytes() <= test.allowance * mib, "peak within load budget");
    }
    GribReader reader;
    reader.OpenFiles(files, 58 * mib, false);
    Expect(!reader.isOk() && reader.isResourceLimitExceeded() &&
               reader.getTotalNumberOfGribRecords() == 0, "reject when the coarsest grid cannot fit");
  }
  GribReader reader;
  // Extra load headroom must not select a finer grid for the same forecast.
  reader.OpenFiles(files, 3 * budget, false);
  if (multiTime) checkGrid(reader, 0.12, -5.7588, 6.12776, false);
  else checkGrid(reader, 0.03, -5.91746, 6.28146, false);
  Expect(reader.PlannedPeakBytes() <= budget, "peak within budget");
  auto* u = reader.getFirstGribRecord(GRB_WIND_VX, LV_ABOV_GND, 10);
  auto* v = reader.getFirstGribRecord(GRB_WIND_VY, LV_ABOV_GND, 10);
  std::cout << "dates=" << reader.getNumberOfDates()
            << " records=" << reader.getTotalNumberOfGribRecords()
            << " retained_bytes=" << reader.RetainedBytes()
            << " planned_peak_bytes=" << reader.PlannedPeakBytes()
            << " grid=" << u->getNi() << 'x' << u->getNj()
            << " west=" << u->getLonMin() << " south=" << u->getLatMin()
            << " spacing=" << u->getDi() << '\n';

  const auto wind = [&](double lon, double lat) {
    return std::pair(u->getInterpolatedValue(lon, lat),
                     v->getInterpolatedValue(lon, lat));
  };
  const auto original = wind(-71, 41);
  std::cout << "viewer U=" << original.first << " V=" << original.second << '\n';
  if (multiTime) {
    // The original is still owned and sampled while a second full replacement
    // is planned against only the remainder of the shared memory budget.
    GribReader candidate;
    candidate.OpenFiles(files, budget - reader.RetainedBytes(), false);
    Expect(!candidate.isOk() && candidate.isResourceLimitExceeded(),
           "full replacement rejected while a forecast is retained");
    Expect(candidate.PlannedPeakBytes() == reader.PlannedPeakBytes(),
           "the same Lambert plan also applies with insufficient headroom");
    Expect(candidate.getTotalNumberOfGribRecords() == 0, "replacement rejected before values decoded");
    Expect(wind(-71, 41) == original && reader.getNumberOfDates() == 48,
           "original forecast remains complete and readable");
    std::cout << candidate.LoadError().utf8_str() << '\n';
  } else {
    // Put the requested point exactly on a destination node. The normal
    // reader uses a zero-aligned grid for the same 0.03 degree tier.
    const auto filename = path.utf8_str();
    auto input = std::unique_ptr<ZUFILE, decltype(&zu_close)>(
        zu_open(filename.data(), "rb"), &zu_close);
    GribV2Record east(input.get(), 1), north(input.get(), 2);
    LambertProjection projection(east.ProjectionGrid());
    LambertMapping mapping(projection, RegularGrid{-72.02, 39.98, 0.03, 69, 69});
    Expect(mapping.Convert(east, &north), "reference grid conversion");
    // Compare a narrow slice across the edge independently traced with GDAL.
    const auto nativePath = path.utf8_str();
    auto edgeInput = std::unique_ptr<ZUFILE, decltype(&zu_close)>(
        zu_open(nativePath.data(), "rb"), &zu_close);
    GribV2Record edgeU(edgeInput.get(), 1), edgeV(edgeInput.get(), 2);
    LambertMapping edge(projection, RegularGrid{-64.78, 39.98, 0.03, 50, 69});
    Expect(edge.Convert(edgeU, &edgeV), "coastal edge conversion");
    Expect(edgeU.isDefined(2, 34) && edgeV.isDefined(2, 34),
           "both components valid at 41 N 64.72 W just inside footprint");
    Expect(!edgeU.isDefined(3, 34) && !edgeV.isDefined(3, 34),
           "both components missing at 41 N 64.69 W just outside footprint");
    const double e = east.getValue(34, 34), n = north.getValue(34, 34);
    std::cout << "node U=" << e << " V=" << n << '\n';
    Expect(std::abs(e - (-5.91333)) < 0.01 && std::abs(n - 6.28445) < 0.01,
           "both components agree with wgrib2 bilinear earth-relative reference");
  }
}

void CheckForecast(GribReader& original, const char* name, bool partial = false) {
  GribReader decoded(wxString::FromUTF8(name));
  Expect(decoded.IsPartial() == partial && decoded.LoadWarning().empty() == !partial,
         "only incomplete forecasts should warn");
  Expect(decoded.isOk() && decoded.getNumberOfDates() == original.getNumberOfDates() &&
             decoded.getTotalNumberOfGribRecords() == original.getTotalNumberOfGribRecords(),
         "decoded forecast retains all dates and records");
  for (const auto& [key, records] : *original.getGribMap()) {
    const auto found = decoded.getGribMap()->find(key);
    Expect(found != decoded.getGribMap()->end() && found->second->size() == records->size(),
           "decoded field and multiplicity match");
    for (std::size_t i = 0; i < records->size(); ++i) {
      const auto* expected = records->at(i);
      const auto* actual = found->second->at(i);
      Expect(actual->getRecordCurrentDate() == expected->getRecordCurrentDate() &&
                 actual->getNi() == expected->getNi() && actual->getNj() == expected->getNj(),
             "decoded field date and dimensions match");
      for (int y = 0; y < expected->getNj(); ++y)
        for (int x = 0; x < expected->getNi(); ++x)
          Expect(actual->getValue(x, y) == expected->getValue(x, y),
                 "decoded field values match");
    }
  }
}

void TestCompressed(const std::string& path, bool padded = false, bool partial = false) {
  std::ifstream stream(path, std::ios::binary);
  std::string contents((std::istreambuf_iterator<char>(stream)), {});
  Expect(!contents.empty(), "compressed compatibility input");
  GribReader original(wxString::FromUTF8(path));
  Expect(original.isOk() && original.getTotalNumberOfGribRecords() > 0,
         "uncompressed compatibility input");
  if (partial) {
    contents += "GRIB";
  } else if (padded) {
    // wind-known has four equally sized messages with distinct fields.
    Expect(original.getTotalNumberOfGribRecords() == 4, "four reference fields");
    const auto size = contents.size() / 4;
    for (int i = 0; i < 4; ++i)
      Expect(contents.compare(i * size, 4, "GRIB") == 0, "wind message boundary");
    contents.insert(3 * size, 2, '\0');
    contents.insert(2 * size, 1, '\0');
    contents.insert(size, 7, '\0');
    contents.insert(0, 3, '\0');
    const char* name = "reader-padded.grb2";
    std::ofstream output(name, std::ios::binary);
    output.write(contents.data(), contents.size());
    output.close();
    Expect(bool(output), "write padded fixture");
    CheckForecast(original, name);
    std::filesystem::remove(name);
  }
  for (bool gzip : {true, false}) {
    // The filename deliberately has no compression suffix.
    const char* name = partial ? (gzip ? "partial-gzip.grb" : "partial-bzip2.grb")
                        : padded ? (gzip ? "padded-gzip.grb" : "padded-bzip2.grb")
                              : (gzip ? "reader-gzip.grb" : "reader-bzip2.grb");
    if (gzip) {
      gzFile archive = gzopen(name, "wb");
      Expect(archive && gzwrite(archive, contents.data(), contents.size()) ==
                            static_cast<int>(contents.size()), "write gzip fixture");
      Expect(gzclose(archive) == Z_OK, "close gzip fixture");
    } else {
      std::string compressed(contents.size() + contents.size() / 100 + 601, '\0');
      auto length = static_cast<unsigned int>(compressed.size());
      Expect(BZ2_bzBuffToBuffCompress(compressed.data(), &length,
                                        contents.data(),
                                        contents.size(), 9, 0, 30) == BZ_OK,
             "compress bzip2 fixture");
      std::ofstream output(name, std::ios::binary);
      output.write(compressed.data(), length);
      output.close();
      Expect(bool(output), "write bzip2 fixture");
    }
    CheckForecast(original, name, partial);
    std::filesystem::remove(name);
  }
}

// These fixtures start with a single grid and no bitmap.
// Keep the tests self-contained by deriving variants from their first message.
std::string FirstMessage(const char* path) {
  std::ifstream input(path, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(input)), {});
  Expect(data.size() >= 16 && data.substr(0, 4) == "GRIB", "GRIB2 fixture");
  std::uint64_t length = 0;
  for (int i = 8; i < 16; ++i)
    length = (length << 8) | static_cast<unsigned char>(data[i]);
  Expect(length >= 20 && length <= data.size() &&
             data.compare(length - 4, 4, "7777") == 0, "GRIB2 message boundary");
  return data.substr(0, length);
}

void Put32(std::string& data, std::size_t pos, std::uint32_t value) {
  for (int byte = 3; byte >= 0; --byte) {
    data.at(pos + byte) = static_cast<char>(value & 255);
    value >>= 8;
  }
}

void CheckMessage(std::string data, bool valid, const char* description,
                  bool resampled = false, const char* path = "reader-validation.grb2") {
  Put32(data, 12, data.size());
  std::ofstream(path, std::ios::binary) << data;
  GribReader reader(wxString::FromUTF8(path));
  std::filesystem::remove(path);
  Expect(reader.isOk() == valid && !reader.IsPartial() &&
             reader.getTotalNumberOfGribRecords() == (valid ? 1 : 0), description);
  Expect(reader.HasResampledLatitudes() == resampled &&
             reader.GridDetails().empty() == !resampled, "grid conversion notice");
}

void CheckDateline(std::string data) {
  constexpr std::size_t grid = 16 + 21;
  const bool mercator = data[grid + 13] == 10;
  constexpr unsigned positive = 179900000, negative = 0x80000000u | positive;
  const char* name = "reader-dateline.grb2";
  for (bool westward : {false, true}) {
    Put32(data, grid + (mercator ? 42 : 50), westward ? negative : positive);
    Put32(data, grid + (mercator ? 55 : 59), westward ? positive : negative);
    data[grid + (mercator ? 59 : 71)] = static_cast<char>(westward ? 0xc0 : 0x40);
    std::ofstream(name, std::ios::binary) << data;
    GribReader reader(wxString::FromUTF8(name));
    std::filesystem::remove(name);
    const auto* rec = reader.getFirstGribRecord();
    Expect(reader.isOk() && rec &&
               reader.HasResampledLatitudes() == (data[grid + 13] != 0), "dateline grid");
    Expect(std::abs(rec->getX(1) - (westward ? -180 : 180)) < 1e-9,
           "use the short longitude span in the declared direction");
    const auto sample = [rec](double lon) {
      return rec->getInterpolatedValue(lon, rec->getY(0), true);
    };
    for (double lon : {179.95, 180., 180.05})
      Expect(sample(lon) != GRIB_NOTDEF &&
                 std::abs(sample(lon) - sample(lon - 360)) < 1e-8,
             "equivalent longitudes must return the same weather value");
    Expect(std::abs(sample(180) - rec->getValue(1, 0)) < 1e-8 &&
               sample(0) == GRIB_NOTDEF, "dateline centre and outside coverage");
  }
}

void CheckGrib1Dateline(const char* windFixture) {
  auto path = std::filesystem::path(windFixture).parent_path() / "current-matching.grb";
  std::ifstream input(path, std::ios::binary);
  std::string field(120, '\0');
  input.read(field.data(), field.size());
  constexpr int grid = 60;
  Expect(input && field[7] == 1 && field[grid + 5] == 0 &&
             field.substr(116) == "7777", "regular GRIB1 current fixture");
  const char* file = "current-dateline.grb";
  for (bool westward : {false, true}) {
    const auto putLongitude = [&](int index, bool negative) {
      unsigned value = 179900u | (negative ? 0x800000u : 0u);
      for (int i = 2; i >= 0; --i, value >>= 8)
        field[grid + index + i] = static_cast<char>(value & 255);
    };
    putLongitude(13, westward);
    putLongitude(20, !westward);
    field[grid + 27] = static_cast<char>(westward ? 0xc0 : 0x40);
    std::ofstream(file, std::ios::binary) << field;
    GribReader reader(wxString::FromUTF8(file));
    std::filesystem::remove(file);
    const auto* rec = reader.getFirstGribRecord();
    Expect(reader.isOk() && rec && std::abs(rec->getDi() - (westward ? -0.1 : 0.1)) < 1e-9,
           "GRIB1 current follows declared scan direction");
    for (double lon : {-180., 180.})
      Expect(std::abs(rec->getInterpolatedValue(lon, 53) - 0.2) < 0.00001,
             "GRIB1 current at the dateline");
  }
}

void TestLatitudeRows() {
  LatitudeGrid grid;
  for (bool northward : {false, true}) {
    double first = northward ? -59.444408 : 59.444408, last = -first;
    Expect(grid.Gaussian(2, 4, northward, first, last), "four Gaussian rows");
    for (bool adjacentI : {true, false}) {
      // Column one follows latitude. Column two lacks its second row.
      auto data = std::make_unique<double[]>(8);
      data[0] = first;
      data[2] = northward ? -19.8757191474 : 19.8757191474;
      data[4] = -data[2];
      data[6] = last;
      data[3] = GRIB_NOTDEF;
      unsigned char mask = adjacentI ? 0xef : 0xfb;
      Expect(grid.Resample(2, 4, GRB_WIND_VX, first, last, data, &mask, adjacentI),
             "resample Gaussian latitudes");
      for (int i = 0; i < 4; ++i)
        Expect(std::abs(data[2*i] - (first + (last-first)*i/3)) < 1e-8,
               "linear latitude field on display rows");
      Expect(data[3] == GRIB_NOTDEF && data[5] == GRIB_NOTDEF &&
                 mask == (adjacentI ? 0xeb : 0xf9), "missing data and bitmap order");
    }
  }
  // PROJ inverse Mercator reference for 25 km steps on a sphere.
  const double first = 40, last = 40.343578400055;
  Expect(grid.Mercator(6371229, 6371229, 0, 25000, 25000, 3, 3,
                       0.449644640878, first, last), "Mercator reference");
  auto values = std::make_unique<double[]>(9);
  values[0] = first;
  values[3] = 40.172006619287;
  values[6] = last;
  Expect(grid.Resample(3, 3, GRB_WIND_VX, first, last, values, nullptr, true) &&
             std::abs(values[3] - (first + last)/2) < 1e-9, "Mercator midpoint");
  values[0] = 359;
  values[3] = 1;
  Expect(grid.Resample(3, 3, GRB_WIND_DIR, first, last, values, nullptr, true) &&
             values[3] > 0.99 && values[3] < 1, "direction wraps through north");
}

void TestReducedAndProjectedGrids() {
  LatitudeGrid grid;
  double west = 0, east = 270;
  int columns = 0;
  Expect(grid.Reduced({2, 4}, 0x10, west, east, columns) && columns == 4 &&
             grid.NativeCount() == 6, "reduced grid with alternating scans");
  auto values = std::make_unique<double[]>(6);
  const double encoded[] = {2, 6, 40, 30, 20, 10};
  std::copy_n(encoded, 6, values.get());
  const double expected[] = {2, 4, 6, 4, 10, 20, 30, 40};
  Expect(grid.Expand(columns, GRB_WIND_VX, values) &&
             std::equal(expected, expected + 8, values.get()),
         "wrap a global parallel and reverse the second row");
  west = 45;
  east = 135;
  Expect(grid.Reduced({4, 8}, 0, west, east, columns) && columns == 3 &&
             grid.NativeCount() == 4, "regional parallel counts");
  Expect(grid.Expand(columns, GRB_WIND_VX, values) &&
             values[0] == GRIB_NOTDEF && values[1] == 2 &&
             values[2] == GRIB_NOTDEF, "no extrapolation outside a regional row");
  Expect(!grid.Reduced({0, 8}, 0, west, east, columns) &&
             !grid.Reduced({4, 8}, 0x20, west, east, columns),
         "reject empty parallels and column scans on reduced grids");

  // NOAA NAM grid 221 and HRRR Alaska both extend across 180 degrees.
  const LambertGrid nam{349, 277, 1, 214.5, 50, 253, 50, 50, 32463, 32463,
                        6371229, 6371229, 64, 0};
  const LambertGrid alaska{1299, 919, 41.612949, 185.117126, 60, 225, 0, 0,
                           3000, 3000, 6371229, 6371229, 64, 0, true};
  for (const auto& source : {nam, alaska}) {
    const auto target = LambertProjection(source).TargetGrid(0.12);
    Expect(target.west < 180 && target.west + target.step * (target.nx - 1) > 180 &&
               target.step * target.nx < 220 && target.south < 55 &&
               target.south + target.step * (target.ny - 1) > 55,
           "continuous projected coverage at the dateline");
  }
}

void TestGrib2Validation(const char* path) {
  TestLatitudeRows();
  TestReducedAndProjectedGrids();
  CheckGrib1Dateline(path);
  const auto first = FirstMessage(path);
  constexpr std::size_t grid = 16 + 21, packing = grid + 72 + 34;
  Expect(first.size() == 197 && first[grid + 4] == 3 && first[packing + 4] == 5,
         "expected 3 by 2 wind fixture layout");
  auto gaussian = first;
  gaussian[grid + 13] = 40;
  // The two central rows of a four-row Gaussian grid.
  Put32(gaussian, grid + 46, 0x80000000u | 19875719u);
  Put32(gaussian, grid + 55, 19875719);
  Put32(gaussian, grid + 67, 2);
  CheckMessage(gaussian, true, "regional Gaussian grid", true);
  CheckDateline(first);
  CheckDateline(gaussian);
  auto reduced = gaussian;
  Put32(reduced, grid, 74);
  reduced[grid + 10] = reduced[grid + 11] = 1;
  Put32(reduced, grid + 30, 0xffffffff);
  Put32(reduced, grid + 50, 0);
  Put32(reduced, grid + 59, 240000000);
  reduced.insert(grid + 72, 2, '\3');
  CheckMessage(reduced, true, "Gaussian grid with explicit parallel counts", true);
  reduced[grid + 72] = 2;
  CheckMessage(reduced, false, "parallel counts disagree with the field length");
  for (auto n : {0u, 62500u, 0x80000000u, 0xffffffffu}) {
    Put32(gaussian, grid + 67, n);
    CheckMessage(gaussian, false, "inconsistent Gaussian row spacing");
  }
  auto mercator = first;
  mercator.at(grid + 13) = 10;
  CheckMessage(mercator, false, "lat/lon body labelled Mercator");
  Put32(mercator, grid + 38, 0);
  Put32(mercator, grid + 42, 0);
  mercator[grid + 46] = 0x30;
  Put32(mercator, grid + 47, 0);
  Put32(mercator, grid + 51, 100000);
  Put32(mercator, grid + 55, 200000);
  mercator[grid + 59] = 0x40;
  Put32(mercator, grid + 60, 0);
  Put32(mercator, grid + 64, 11119892);
  Put32(mercator, grid + 68, 11119898);
  CheckMessage(mercator, true, "equatorial Mercator grid", true);
  CheckDateline(mercator);
  auto alternating = mercator;
  alternating[grid + 59] = 0x50;
  // Reverse the three packed 24-bit samples of the second row.
  for (int k = 0; k < 3; ++k)
    std::swap(alternating[alternating.size() - 13 + k],
              alternating[alternating.size() - 7 + k]);
  std::ofstream("ordinary.grb2", std::ios::binary) << mercator;
  std::ofstream("alternate.grb2", std::ios::binary) << alternating;
  GribReader ordinary("ordinary.grb2"), alternate("alternate.grb2");
  std::filesystem::remove("ordinary.grb2");
  std::filesystem::remove("alternate.grb2");
  Expect(ordinary.isOk() && alternate.isOk(), "Mercator scan directions");
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 3; ++x)
      Expect(ordinary.getFirstGribRecord()->getValue(x, y) ==
                 alternate.getFirstGribRecord()->getValue(x, y),
             "alternating Mercator rows put each sample in the correct column");
  Put32(mercator, grid + 47, 90000000);
  CheckMessage(mercator, false, "Mercator true scale at the pole");

  auto complex = first;
  complex.insert(packing + 21, 26, '\0');
  Put32(complex, packing, 47);
  complex[packing + 10] = 2;
  complex[packing + 21] = 1;
  CheckMessage(complex, false, "payload without complex packing groups");
  // One group, zero group reference, original 24-bit values.
  complex[packing + 19] = 0;
  Put32(complex, packing + 31, 1);
  complex[packing + 35] = 24;
  complex[packing + 41] = 1;
  Put32(complex, packing + 42, 6);
  CheckMessage(complex, true, "one complex packing group");

  std::ifstream input(path, std::ios::binary);
  std::string complete((std::istreambuf_iterator<char>(input)), {});
  GribReader reference(wxString::FromUTF8(path));
  const char* name = "reader-tail.grb2";
  for (auto length : {4u, 16u, 98u, 193u}) {
    std::ofstream(name, std::ios::binary) << complete << first.substr(0, length);
    CheckForecast(reference, name, true);
  }
  std::ofstream(name, std::ios::binary) << complete << std::string(16, '\0');
  CheckForecast(reference, name);
  std::filesystem::remove(name);
  TestCompressed(path, false, true);
}

}  // namespace

int main(int argc, char** argv) {
  JasperRuntime jasper;
  if (argc == 3 && std::string(argv[2]) == "--grib2-validation") {
    TestGrib2Validation(argv[1]);
    return 0;
  }
  if (argc == 3 && std::string(argv[2]) == "--mixed-latitude-scan") {
    TestMixedLatitudeScan(wxString::FromUTF8(argv[1]));
    return 0;
  }
  if (argc == 3 && std::string(argv[2]) == "--nul-padding") {
    TestCompressed(argv[1], true);
    return 0;
  }
  if (argc == 3 && std::string(argv[2]) == "--compressed") {
    TestCompressed(argv[1]);
    return 0;
  }
  if (argc == 3 && (std::string(argv[2]) == "--lambert" ||
                    std::string(argv[2]) == "--lambert-48")) {
    TestLambert(wxString::FromUTF8(argv[1]), std::string(argv[2]) == "--lambert-48");
    return 0;
  }
  Expect(GribV2DataTypeForParameter(10, 0, 3) == GRB_HTSGW,
         "GRIB2 significant wave height should be recognized");
  Expect(GribV2DataTypeForParameter(10, 0, 10) == GRB_WVDIR,
         "GRIB2 primary wave direction should be recognized");
  Expect(GribV2DataTypeForParameter(10, 0, 11) == GRB_WVPER,
         "GRIB2 primary wave period should be recognized");
  Expect(GribV2DataTypeForParameter(0, 2, 22) == GRB_WIND_GUST,
         "GRIB2 wind gust should be recognized");
  Expect(GribV2DataTypeForParameter(0, 1, 8) == GRB_PRECIP_TOT,
         "GRIB2 total precipitation should be recognized");
  Expect(GribV2DataTypeForParameter(0, 6, 1) == GRB_CLOUD_TOT,
         "GRIB2 total cloud cover should be recognized");
  Expect(GribV2DataTypeForParameter(0, 7, 6) == GRB_CAPE,
         "GRIB2 CAPE should be recognized");
  Expect(GribV2DataTypeForParameter(0, 16, 196) == GRB_COMP_REFL,
         "GRIB2 composite reflectivity should be recognized");
  Expect(GribV2DataTypeForParameter(0, 1, 1) == GRB_HUMID_REL,
         "GRIB2 relative humidity should be recognized");

  // Weather Routing requests arbitrary timeline times from xGRIB. Verify the
  // interpolation used for a regional-to-global model handover can bridge
  // aligned grids with different resolutions (UKV/GFS is a 10:1 ratio).
  InterpolationFixtureRecord fineU(0.1, 2.0), fineV(0.1, 0.0);
  InterpolationFixtureRecord coarseU(1.0, 4.0), coarseV(1.0, 0.0);
  GribRecord* interpolatedV = nullptr;
  std::unique_ptr<GribRecord> interpolatedU(GribRecord::Interpolated2DRecord(
      interpolatedV, fineU, fineV, coarseU, coarseV, 0.5));
  std::unique_ptr<GribRecord> interpolatedVOwner(interpolatedV);
  Expect(interpolatedU && interpolatedVOwner,
         "mixed-resolution vector interpolation should succeed");
  Expect(interpolatedU->getNi() == 2 && interpolatedU->getNj() == 2,
         "mixed-resolution interpolation should use the common coarse grid");
  Expect(std::abs(interpolatedU->getValue(0, 0) - 3.0) < 1e-9,
         "mixed-resolution interpolation should blend vector magnitude");

  InterpolationFixtureRecord offsetCoarseU(1.0, 4.0, 0.03);
  InterpolationFixtureRecord offsetCoarseV(1.0, 0.0, 0.03);
  interpolatedV = nullptr;
  std::unique_ptr<GribRecord> offsetInterpolatedU(
      GribRecord::Interpolated2DRecord(interpolatedV, fineU, fineV,
                                       offsetCoarseU, offsetCoarseV, 0.5));
  std::unique_ptr<GribRecord> offsetInterpolatedVOwner(interpolatedV);
  Expect(offsetInterpolatedU && offsetInterpolatedVOwner,
         "misaligned regional/global grids should use spatial sampling");
  Expect(std::abs(offsetInterpolatedU->getValue(0, 0) - 3.0) < 1e-9,
         "misaligned-grid sampling should preserve the temporal blend");

  DatelineFixtureRecord crossingU(170,190,2), crossingV(170,190,0);
  DatelineFixtureRecord shiftedU(-190,-170,4), shiftedV(-190,-170,0);
  DatelineFixtureRecord globalU(-180,179.75,4), globalV(-180,179.75,0);
  DatelineFixtureRecord seamCoarseU(170,190,4,.5), seamCoarseV(170,190,0,.5);
  for (const auto& pair : {std::pair<const GribRecord*,const GribRecord*>{&shiftedU,&shiftedV},
                           std::pair<const GribRecord*,const GribRecord*>{&globalU,&globalV},
                           std::pair<const GribRecord*,const GribRecord*>{&seamCoarseU,&seamCoarseV}}) {
    interpolatedV = nullptr;
    std::unique_ptr<GribRecord> u(GribRecord::Interpolated2DRecord(
        interpolatedV,crossingU,crossingV,*pair.first,*pair.second,.5));
    std::unique_ptr<GribRecord> v(interpolatedV);
    Expect(u && v,"date-line timeline/provider handover interpolation");
    for (double longitude : {179.75,180.0,-180.0,-179.75}) {
      Expect(std::abs(u->getInterpolatedValue(longitude,0)-3)<1e-8,
             "interpolated wind is available on both sides of the date line");
      Expect(std::abs(v->getInterpolatedValue(longitude,0))<1e-8,
             "paired vector interpolation retains both halves");
    }
  }

  Expect(argc == 2 || argc == 3,
         "usage: xgrib_reader_integration_tests FILE.grb "
         "[--any|--combined|--combined-all|--long-current|--tonga|--dateline|--jpeg|--ccsds|--malformed]");

  GribReader reader(wxString::FromUTF8(argv[1]));
  const std::string mode = argc == 3 ? argv[2] : "";
  if (mode == "--malformed") {
    Expect(!reader.isOk(), "malformed GRIB2 message must be rejected");
    return 0;
  }
  Expect(reader.isOk(), "xGRIB reader rejected native generator output");
  if (mode == "--ccsds") {
    // Keep the encoded block intact and add unrelated data inside Section 7.
    auto extra = FirstMessage(argv[1]);
    std::size_t section7 = 16;
    while (extra.at(section7 + 4) != 7) {
      std::uint32_t length = 0;
      for (int i = 0; i < 4; ++i)
        length = (length << 8) | static_cast<unsigned char>(extra.at(section7 + i));
      Expect(length >= 5 && length < extra.size() - section7, "CCSDS section layout");
      section7 += length;
    }
    extra.insert(extra.size() - 4, 64, '\0');
    Put32(extra, section7, extra.size() - 4 - section7);
    CheckMessage(extra, false, "unexpected data after padded CCSDS block",
                 false, "reader-ccsds-extra.grb2");
    Expect(reader.getTotalNumberOfGribRecords() == 7,
           "all CCSDS fixture fields are readable");
    const auto fixture = std::string(argv[1]);
    std::ifstream expected(fixture.substr(0, fixture.rfind('.')) + "-values.txt");
    Expect(bool(expected), "CCSDS fixture reference opens");
    std::string line;
    int checked = 0, missing = 0;
    while (std::getline(expected, line)) {
      if (line.empty() || line[0] == '#') continue;
      std::istringstream row(line);
      int type;
      time_t time;
      double lat, lon, reference;
      Expect(bool(row >> type >> time >> lat >> lon >> reference),
             "CCSDS reference row");
      const bool wind = type == GRB_WIND_VX || type == GRB_WIND_VY;
      const auto* record = reader.getGribRecord(
          type, wind ? LV_ABOV_GND : LV_GND_SURF, wind ? 10 : 0, time);
      Expect(record != nullptr, "CCSDS parameter and forecast time");
      lon -= 360 * std::round((lon - record->getX(0)) / 360);
      const int x = std::lround((lon - record->getX(0)) / record->getDi());
      const int y = std::lround((lat - record->getY(0)) / record->getDj());
      Expect(x >= 0 && y >= 0 && x < record->getNi() && y < record->getNj(),
             "CCSDS grid geometry");
      const double actual = record->getValue(x, y);
      if (reference == GRIB_NOTDEF) {
        Expect(actual == GRIB_NOTDEF, "CCSDS bitmap marks missing values");
        ++missing;
      } else {
        Expect(std::abs(actual - reference) < 1e-7,
               "CCSDS value matches ecCodes");
      }
      ++checked;
    }
    Expect(checked == 1260 && missing == 204, "complete CCSDS field comparison");
    return 0;
  }
  if (mode == "--jpeg") {
    Expect(reader.getTotalNumberOfGribRecords() == 1,
           "JPEG fixture should decode to one wind field");
    const GribRecord* record = reader.getFirstGribRecord();
    Expect(record != nullptr, "JPEG fixture record");
    std::ifstream expected(std::string(argv[1]) + ".values");
    std::size_t count = 0;
    expected >> count;
    Expect(expected && count == static_cast<std::size_t>(record->getNi()) *
                                  record->getNj(), "JPEG reference field size");
    for (std::size_t index = 0; index < count; ++index) {
      double reference;
      expected >> reference;
      Expect(static_cast<bool>(expected), "JPEG reference value");
      const double actual = record->getValue(index % record->getNi(),
                                             index / record->getNi());
      Expect(std::abs(actual - reference) <=
                 1e-8 * std::max(1.0, std::abs(reference)),
             "JPEG field differs from ecCodes reference");
    }
    std::cout << "xGRIB JPEG field matches ecCodes reference\n";
    return 0;
  }
  if (mode == "--dateline") {
    std::set<int> sampled;
    for (const auto& [key,records] : *reader.getGribMap()) {
      (void)key;
      if (!records) continue;
      for (const auto* record : *records) {
        const int type = record->getDataType();
        if (type != GRB_WIND_VX && type != GRB_WIND_VY &&
            type != GRB_UOGRD && type != GRB_VOGRD && type != GRB_HTSGW)
          continue;
        for (double longitude : {179.75,180.0,-180.0,-179.75}) {
          const double value = record->getInterpolatedValue(longitude,0);
          Expect(value != GRIB_NOTDEF && std::isfinite(value),
                 "weather/current/waves sample continuously through 180 degrees");
        }
        sampled.insert(type);
      }
    }
    Expect(sampled.size()==5,"crossing GRIB contains both wind/current components and waves");
    std::cout << "xGRIB reader sampled wind, current and waves across the date line\n";
    return 0;
  }
  if (mode == "--tonga") {
    std::set<int> sampled;
    for (const auto& [key, records] : *reader.getGribMap()) {
      (void)key;
      if (!records) continue;
      for (const auto* record : *records) {
        const int type = record->getDataType();
        if (type != GRB_WIND_VX && type != GRB_WIND_VY &&
            type != GRB_UOGRD && type != GRB_VOGRD)
          continue;
        const double value = record->getInterpolatedValue(-175.0, -20.0);
        Expect(value != GRIB_NOTDEF && std::isfinite(value),
               "global weather and regional current must be sampleable at Tonga");
        sampled.insert(type);
      }
    }
    Expect(sampled.size() == 4, "Tonga has both wind and current components");
    std::cout << "xGRIB reader sampled wind and current at 20 S, 175 W\n";
    return 0;
  }
  if (mode == "--any") {
    Expect(reader.getTotalNumberOfGribRecords() > 0,
           "generated GRIB should contain at least one recognized record");
    std::cout << "xGRIB reader accepted generated output\n";
    return 0;
  }
  Expect(mode.empty() || mode == "--combined" || mode == "--combined-all" ||
             mode == "--long-current",
         "unknown reader test option");

  if (mode == "--long-current") {
    Expect(reader.getTotalNumberOfGribRecords() == 12,
           "long-range combined fixture should contain twelve records");
    Expect(reader.getNumberOfDates() == 4,
           "long-range fixture should expose hours 0, 255, 256 and 360");
    int windU = 0, windV = 0, currentU = 0, currentV = 0;
    for (const auto& [key, records] : *reader.getGribMap()) {
      (void)key;
      if (!records) continue;
      for (const GribRecord* record : *records) {
        if (record->getDataType() == GRB_WIND_VX) ++windU;
        if (record->getDataType() == GRB_WIND_VY) ++windV;
        if (record->getDataType() == GRB_UOGRD) ++currentU;
        if (record->getDataType() == GRB_VOGRD) ++currentV;
      }
    }
    Expect(windU == 2 && windV == 2,
           "long-range fixture should retain both weather components");
    Expect(currentU == 4 && currentV == 4,
           "xGRIB should decode both GRIB1 current components beyond hour 255");
    std::cout << "xGRIB reader accepted combined weather/current leads "
                 "through hour 360\n";
    return 0;
  }

  if (mode == "--combined-all") {
    int windU = 0, windV = 0, currentU = 0, currentV = 0;
    int gust = 0, precipitation = 0, cloud = 0, cape = 0, reflectivity = 0;
    int humidity = 0, pressure = 0, temperature = 0, geopotential = 0;
    for (const auto& [key, records] : *reader.getGribMap()) {
      (void)key;
      if (!records) continue;
      for (const GribRecord* record : *records) {
        switch (record->getDataType()) {
          case GRB_WIND_VX:
            ++windU;
            break;
          case GRB_WIND_VY:
            ++windV;
            break;
          case GRB_UOGRD:
            ++currentU;
            break;
          case GRB_VOGRD:
            ++currentV;
            break;
          case GRB_WIND_GUST:
            ++gust;
            break;
          case GRB_PRECIP_TOT:
            ++precipitation;
            break;
          case GRB_CLOUD_TOT:
            ++cloud;
            break;
          case GRB_CAPE:
            ++cape;
            break;
          case GRB_COMP_REFL:
            ++reflectivity;
            break;
          case GRB_HUMID_REL:
            ++humidity;
            break;
          case GRB_PRESSURE:
            ++pressure;
            break;
          case GRB_TEMP:
            ++temperature;
            break;
          case GRB_GEOPOT_HGT:
            ++geopotential;
            break;
        }
      }
    }
    Expect(windU == 3 && windV == 3,
           "all-data fixture should retain surface and pressure-level winds");
    Expect(currentU == 3 && currentV == 3,
           "all-data fixture should retain both current components");
    Expect(gust >= 1 && precipitation >= 1 && cloud >= 1 && cape >= 1 &&
               reflectivity >= 1,
           "all-data fixture should retain marine and convective fields");
    Expect(humidity >= 2 && pressure >= 1 && temperature >= 2 &&
               geopotential >= 1,
           "all-data fixture should retain surface and upper-air fields");
    std::cout << "xGRIB reader accepted every display-data class in combined "
                 "weather/current output\n";
    return 0;
  }

  if (mode == "--combined") {
    Expect(reader.getTotalNumberOfGribRecords() == 10,
           "combined fixture should contain ten recognized records");
    Expect(reader.getNumberOfDates() == 3,
           "combined fixture should expose the three-time union");
    int windU = 0, windV = 0, currentU = 0, currentV = 0;
    GribRecord* firstWindU = nullptr;
    GribRecord* firstCurrentU = nullptr;
    for (const auto& [key, records] : *reader.getGribMap()) {
      (void)key;
      if (!records) continue;
      for (GribRecord* record : *records) {
        if (record->getDataType() == GRB_WIND_VX) {
          ++windU;
          if (!firstWindU) firstWindU = record;
        } else if (record->getDataType() == GRB_WIND_VY) {
          ++windV;
        } else if (record->getDataType() == GRB_UOGRD) {
          ++currentU;
          if (!firstCurrentU) firstCurrentU = record;
        } else if (record->getDataType() == GRB_VOGRD) {
          ++currentV;
        }
      }
    }
    Expect(windU == 2 && windV == 2,
           "combined fixture should retain both wind components");
    Expect(currentU == 3 && currentV == 3,
           "combined fixture should retain both current components");
    Expect(firstWindU && firstCurrentU,
           "combined fixture fields should be accessible");
    Expect(firstWindU->getNi() == 3 && firstWindU->getNj() == 2 &&
               firstCurrentU->getNi() == 3 && firstCurrentU->getNj() == 2,
           "combined fixture grids should retain their expected shape");
    Expect(NormalizeLongitude(firstWindU->getLonMin()) >= -6.3001 &&
               NormalizeLongitude(firstWindU->getLonMax()) <= -6.0999 &&
               firstWindU->getLatMin() >= 52.9999 &&
               firstWindU->getLatMax() <= 53.1001,
           "xGRIB production reader should retain the expected extent");
    std::cout << "xGRIB reader accepted and classified combined wind/current "
                 "output\n";
    return 0;
  }
  Expect(reader.getTotalNumberOfGribRecords() == 6,
         "native generator fixture should contain six current records");
  Expect(reader.getNumberOfDates() == 3,
         "native generator fixture should contain three valid times");

  int uRecords = 0;
  int vRecords = 0;
  GribRecord* firstU = nullptr;
  GribRecord* firstV = nullptr;
  for (const auto& [key, records] : *reader.getGribMap()) {
    (void)key;
    if (!records) continue;
    for (const GribRecord* record : *records) {
      if (record->getDataType() == GRB_UOGRD) {
        ++uRecords;
        if (!firstU) firstU = const_cast<GribRecord*>(record);
      }
      if (record->getDataType() == GRB_VOGRD) {
        ++vRecords;
        if (!firstV) firstV = const_cast<GribRecord*>(record);
      }
    }
  }
  Expect(uRecords == 3, "expected three U-current records");
  Expect(vRecords == 3, "expected three V-current records");
  Expect(xgrib::IsRenderableCurrentRecordPair(firstU, firstV),
         "native generator fixture currents should be renderable");
  const double original = firstU->getValue(0, 0);
  firstU->setValue(0, 0, 12.001);
  firstV->setValue(0, 0, 0.0);
  Expect(!xgrib::IsRenderableCurrentRecordPair(firstU, firstV),
         "one implausible vector must reject the complete current record pair");
  firstU->setValue(0, 0, original);

  GribRecordSet displayed(1);
  displayed.m_GribRecordPtrArray[Idx_SEACURRENT_VX] = firstU;
  auto* mutableGrid = displayed.MutableRecord(Idx_SEACURRENT_VX);
  Expect(mutableGrid != firstU, "overlay must own a grid before filling it");
  mutableGrid->setValue(0, 0, original + 1.0);
  Expect(firstU->getValue(0, 0) == original, "rendering must preserve decoded forecast cells");
  Expect(displayed.MutableRecord(Idx_SEACURRENT_VX) == mutableGrid,
         "repeated rendering should reuse the display grid");

  std::cout << "xGRIB reader accepted native generator output\n";
  return 0;
}
