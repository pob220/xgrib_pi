#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cmath>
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

}  // namespace

int main(int argc, char** argv) {
  JasperRuntime jasper;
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
