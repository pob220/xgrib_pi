/**********************************************************************
zyGrib: meteorological GRIB file viewer
Copyright (C) 2008 - Jacques Zaninetti - http://www.zygrib.org

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
***********************************************************************/
/**
 * \file
 * \implements \ref GribReader.h
 */

#include "GribReader.h"
#include "GribV1Record.h"
#include "GribV2Record.h"
#include <cassert>
#include <memory>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <wx/intl.h>
#include "GribDecodeLimits.h"
#include "SystemMemory.h"

//-------------------------------------------------------------------------------
GribReader::GribReader()
    : fileSize(0), retainedBytes(0), resourceLimitExceeded(false) {
  ok = false;
  dewpointDataStatus = NO_DATA_IN_FILE;
}
//-------------------------------------------------------------------------------
GribReader::GribReader(const wxString fname) : GribReader() {
  ok = false;
  dewpointDataStatus = NO_DATA_IN_FILE;
  if (fname != "") {
    openFile(fname);
  } else {
    clean_all_vectors();
  }
}
//-------------------------------------------------------------------------------
GribReader::~GribReader() {
  clean_all_vectors();
}

//-------------------------------------------------------------------------------
void GribReader::clean_all_vectors() {
  std::map<std::string, std::vector<GribRecord*>*>::iterator it;
  for (it = mapGribRecords.begin(); it != mapGribRecords.end(); it++) {
    std::vector<GribRecord*>* ls = (*it).second;
    clean_vector(*ls);
    delete ls;
  }
  mapGribRecords.clear();
  retainedBytes = 0;
}
//-------------------------------------------------------------------------------
void GribReader::clean_vector(std::vector<GribRecord*>& ls) {
  std::vector<GribRecord*>::iterator it;
  for (it = ls.begin(); it != ls.end(); it++) {
    delete *it;
    *it = nullptr;
  }
  ls.clear();
}

namespace {
std::uint64_t RecordBytes(std::size_t points) {
  return std::uint64_t(points) * sizeof(double) + (points + 7) / 8 +
         sizeof(GribV2Record) + 512;
}
}

bool GribReader::RequireRecordSpace(const GribRecord& record) {
  std::size_t count;
  if (!grib_decode::gridSize(record.getNi(), record.getNj(), count)) return false;
  if (retainedBytes > byteBudget || RecordBytes(count) > byteBudget - retainedBytes) {
    resourceLimitExceeded = true;
    ok = false;
    loadError = _("GRIB set exceeds the safe memory limit.");
    return false;
  }
  return true;
}

//---------------------------------------------------------------------------------
bool GribReader::storeRecordInMap(GribRecord* rec) {
  // Takes ownership even if allocation of a key, list or map node fails.
  std::unique_ptr<GribRecord> owner(rec);
  if (!rec) return false;
  if (!RequireRecordSpace(*rec)) return false;
  const auto bytes = RecordBytes(std::size_t(rec->getNi()) * rec->getNj());
  const std::string key = rec->getKey();
  auto it = mapGribRecords.find(key);
  if (it == mapGribRecords.end()) {
    std::unique_ptr<std::vector<GribRecord*>> list(new std::vector<GribRecord*>);
    list->push_back(rec);
    mapGribRecords.emplace(key, list.get());
    list.release();
  } else {
    it->second->push_back(rec);
  }
  owner.release();
  retainedBytes += static_cast<std::size_t>(bytes);
  return true;
}

//---------------------------------------------------------------------------------
static bool RecordIsWind(GribRecord* rec) {
  return rec->getDataType() == GRB_WIND_VX ||
         rec->getDataType() == GRB_WIND_VY ||
         rec->getDataType() == GRB_WIND_DIR ||
         rec->getDataType() == GRB_WIND_SPEED;
}

//---------------------------------------------------------------------------------
static bool RecordIsGust(GribRecord* rec) {
  return rec->getDataType() == GRB_WIND_GUST_VX ||
         rec->getDataType() == GRB_WIND_GUST_VY ||
         rec->getDataType() == GRB_WIND_GUST;
}

static bool RecordIsCurrent(GribRecord* rec) {
  return rec->getDataType() == GRB_UOGRD || rec->getDataType() == GRB_VOGRD ||
         rec->getDataType() == GRB_CUR_DIR ||
         rec->getDataType() == GRB_CUR_SPEED;
}

namespace {
bool KeepRecord(GribRecord* rec) {
  if (!rec->isDataKnown()) return false;
  const auto type = rec->getDataType();
  const auto level = rec->getLevelType();
  const auto value = rec->getLevelValue();
  const bool surface = level == LV_GND_SURF && value == 0;
  const bool isobaric = level == LV_ISOBARIC &&
      (value == 850 || value == 700 || value == 500 || value == 300);
  if (RecordIsWind(rec))
    return level == LV_GND_SURF || (level == LV_ABOV_GND && value == 10) || isobaric;
  if (RecordIsCurrent(rec)) return true;
  if (RecordIsGust(rec)) return surface;
  switch (type) {
    case GRB_PRESSURE: return surface || (level == LV_MSL && value == 0);
    case GRB_TEMP:
    case GRB_HUMID_REL: return isobaric || (level == LV_ABOV_GND && value == 2);
    case GRB_GEOPOT_HGT: return isobaric;
    case GRB_CLOUD_TOT:
    case GRB_COMP_REFL: return level == LV_ATMOS_ALL && value == 0;
    case GRB_PRECIP_TOT:
    case GRB_PRECIP_RATE:
    case GRB_WTMP:
    case GRB_CAPE: return surface;
    case GRB_HTSGW:
    case GRB_PER:
    case GRB_DIR:
    case GRB_WVHGT:
    case GRB_WVPER:
    case GRB_WVDIR:
    case GRB_CRAIN: return true;
  }
  return false;
}

// A parser continuation owns the encoded message separately from grids that
// are waiting for their second vector component or have already been stored.
class RecordStream {
public:
  explicit RecordStream(ZUFILE* input) : file(input) {}

  std::unique_ptr<GribRecord> Next(bool inventory, std::size_t budget) {
    incompleteMessage = false;
    if (continuation) {
      auto record = std::move(continuation);
      record->ReadNextDataSet(file, budget);
      incompleteMessage = !record->isOk();
      continuation = record->TakeContinuation(++id);
      return record;
    }
    const long position = zu_tell(file);
    // A backward seek in bzip2 restarts decompression from byte zero.
    // Keep the stream sequential and try the last successful edition first.
    if (file->type != ZU_COMPRESS_NONE) return NextCompressed(inventory, budget);
    unsigned char header[8];
    const int count = zu_read(file, header, sizeof header);
    if (count == 0) { finished = true; return {}; }
    if (count < 0 || zu_seek(file, position, SEEK_SET) != 0) return {};
    if (count < 8 && count > 0 && std::all_of(header, header + count, [](auto byte) { return byte == 0; })) {
      finished = true;
      return {};
    }
    bool secondEdition = previousV2;
    if (count == 8 && !memcmp(header, "GRIB", 4)) secondEdition = header[7] == 2;
    if (!secondEdition) {
      auto record = std::make_unique<GribV1Record>(file, id, inventory);
      if (record->isOk()) { previousV2 = false; return record; }
    }
    auto record = std::make_unique<GribV2Record>(file, id, inventory, budget);
    if (record->isOk()) {
      continuation = record->TakeContinuation(++id);
      previousV2 = true;
      return record;
    }
    incompleteMessage = record->HasMessageHeader();
    if (secondEdition && (count != 8 || memcmp(header, "GRIB", 4)))
      return std::make_unique<GribV1Record>(file, id, inventory);
    return record;
  }

  bool finished{};
  bool incompleteMessage{};

private:
  std::unique_ptr<GribRecord> NextCompressed(bool inventory, std::size_t budget) {
    const long start = zu_tell(file);
    if (!previousV2) {
      auto record = std::make_unique<GribV1Record>(file, id, inventory);
      if (record->isOk()) return record;
      // GRIB1 also sets EOF and rewinds when it sees a GRIB2 header.
      if (zu_seek(file, start, SEEK_SET) != 0) return record;
    }
    auto record = std::make_unique<GribV2Record>(file, id, inventory, budget);
    if (record->isOk()) {
      continuation = record->TakeContinuation(++id);
      previousV2 = true;
      return record;
    }
    incompleteMessage = record->HasMessageHeader();
    // Test for clean EOF only after a failed record. On ordinary compressed
    // files the input remains sequential for every successful record.
    unsigned char trailing;
    if (zu_seek(file, start, SEEK_SET) != 0) return record;
    if (zu_read(file, &trailing, 1) == 0) { finished = true; return {}; }
    if (!previousV2 || zu_seek(file, start, SEEK_SET) != 0) return record;
    auto fallback = std::make_unique<GribV1Record>(file, id, inventory);
    if (fallback->isOk()) previousV2 = false;
    return fallback;
  }

  ZUFILE* file;
  bool previousV2{};
  int id{1};
  std::unique_ptr<GribV2Record> continuation;
};

int VectorComponent(int type) {
  switch (type) {
    case GRB_WIND_VX: return 1;
    case GRB_WIND_VY: return -1;
    case GRB_WIND_GUST_VX: return 2;
    case GRB_WIND_GUST_VY: return -2;
    case GRB_UOGRD: return 3;
    case GRB_VOGRD: return -3;
    default: return 0;
  }
}

struct PlannedField {
  std::size_t grid{};
  std::uint64_t sourceBytes{}, scratch{};
  std::string product;
  int component{};
  bool keep{}, projected{}, gridRelative{};
  std::size_t partner{SIZE_MAX};
};

struct PlannedGrid {
  LambertProjection projection;
  RegularGrid target;
  std::unique_ptr<LambertMapping> mapping;
};

using InputFile = std::unique_ptr<ZUFILE, decltype(&zu_close)>;
struct PlannedFile {
  wxString name;
  InputFile input;
  std::size_t end{};
  bool projected{}, complete{};
};

constexpr auto kScratchAllowance = 4u * 1024 * 1024;
}

//---------------------------------------------------------------------------------
void GribReader::copyFirstCumulativeRecord(int dataType, int levelType,
                                           int levelValue) {
  time_t dateref = getRefDate();
  GribRecord* rec = getGribRecord(dataType, levelType, levelValue, dateref);
  if (rec == nullptr) {
    rec = getFirstGribRecord(dataType, levelType, levelValue);
    if (rec != nullptr) {
      if (!RequireRecordSpace(*rec)) return;
      std::unique_ptr<GribRecord> r2(new GribRecord(*rec));
      r2->setRecordCurrentDate(dateref);  // 1er enregistrement factice
      if (!storeRecordInMap(r2.release())) return;
    }
  }
}
/*
//---------------------------------------------------------------------------------
void  GribReader::removeFirstCumulativeRecord (int dataType,int levelType,int
levelValue)
{
    time_t dateref = getRefDate();
    GribRecord *rec = getFirstGribRecord(dataType, levelType, levelValue);

    if (rec!=nullptr  &&  rec->getRecordCurrentDate() == dateref)
    {
        std::vector<GribRecord *> *liste = getListOfGribRecords(dataType,
levelType, levelValue); if (liste != nullptr) { std::vector<GribRecord
*>::iterator it; for (it=liste->begin(); it!=liste->end() && (*it)!=rec; it++)
            {
            }
            if ((*it) == rec) {
                liste->erase(it);
            }
        }
    }
}
*/
void GribReader::copyMissingWaveRecords(int dataType, int levelType,
                                        int levelValue) {
  std::set<time_t> setdates = getListDates();
  std::set<time_t>::iterator itd, itd2;
  for (itd = setdates.begin(); itd != setdates.end(); itd++) {
    time_t date = *itd;
    GribRecord* rec = getGribRecord(dataType, levelType, levelValue, date);
    if (rec == nullptr) {
      itd2 = itd;
      itd2++;  // next date
      if (itd2 != setdates.end()) {
        time_t date2 = *itd2;
        GribRecord* rec2 =
            getGribRecord(dataType, levelType, levelValue, date2);
        if (rec2 && rec2->isOk()) {
          // create a copied record from date2
          if (!RequireRecordSpace(*rec2)) return;
          std::unique_ptr<GribRecord> r2(new GribRecord(*rec2));
          r2->setRecordCurrentDate(date);
          if (!storeRecordInMap(r2.release())) return;
        }
      }
    }
  }
}

void GribReader::computeAccumulationRecords(int dataType, int levelType,
                                            int levelValue) {
  std::set<time_t> setdates = getListDates();
  std::set<time_t>::reverse_iterator rit;
  GribRecord* prev = 0;
  int p1 = 0, p2 = 0;

  if (setdates.empty()) return;

  // XXX only work if P2 -P1 === time
  for (rit = setdates.rbegin(); rit != setdates.rend(); ++rit) {
    time_t date = *rit;
    GribRecord* rec = getGribRecord(dataType, levelType, levelValue, date);
    if (rec && rec->isOk()) {
      // XXX double check reference date and timerange
      if (prev != 0) {
        if (prev->getPeriodP1() == rec->getPeriodP1()) {
          // printf("substract %d %d %d\n", prev->getPeriodP1(),
          // prev->getPeriodP2(), prev->getPeriodSec());
          if (rec->getTimeRange() == 4) {
            // accumulation
            // prev = prev -rec
            prev->Substract(*rec);
            p1 = rec->getPeriodP2();
          } else if (rec->getTimeRange() == 3) {
            // average
            // prev = (prev*d2 - rec*d1) / (double) (d2 - d1);
            prev->Average(*rec);
            p1 = rec->getPeriodP2();
          }
        }
        // convert to mm/h
        if (p2 > p1 && rec->getTimeRange() == 4) {
          prev->multiplyAllData(1.0 / (p2 - p1));
        }
        p2 = p1 = 0;
      }
      prev = rec;
      p1 = prev->getPeriodP1();
      p2 = prev->getPeriodP2();
    }
  }
  if (prev != 0 && p2 > p1 && prev->getTimeRange() == 4) {
    // the last one
    prev->multiplyAllData(1.0 / (p2 - p1));
  }
}

//---------------------------------------------------------------------------------
void GribReader::copyFirstCumulativeRecord() {
  copyFirstCumulativeRecord(GRB_CLOUD_TOT, LV_ATMOS_ALL, 0);
  copyFirstCumulativeRecord(GRB_PRECIP_TOT, LV_GND_SURF, 0);
}
/*
//---------------------------------------------------------------------------------
void  GribReader::removeFirstCumulativeRecord()
{
    removeFirstCumulativeRecord(GRB_TMIN, LV_ABOV_GND, 2);
    removeFirstCumulativeRecord(GRB_TMAX, LV_ABOV_GND, 2);
    removeFirstCumulativeRecord(GRB_CLOUD_TOT,   LV_ATMOS_ALL, 0);
    removeFirstCumulativeRecord(GRB_PRECIP_TOT,  LV_GND_SURF, 0);
    removeFirstCumulativeRecord(GRB_PRECIP_RATE, LV_GND_SURF, 0);
    removeFirstCumulativeRecord(GRB_SNOW_CATEG,  LV_GND_SURF, 0);
    removeFirstCumulativeRecord(GRB_FRZRAIN_CATEG, LV_GND_SURF, 0);
}
*/
void GribReader::copyMissingWaveRecords() {
  copyMissingWaveRecords(GRB_HTSGW, LV_GND_SURF, 0);
  copyMissingWaveRecords(GRB_WVDIR, LV_GND_SURF, 0);
  copyMissingWaveRecords(GRB_WVPER, LV_GND_SURF, 0);
  copyMissingWaveRecords(GRB_DIR, LV_GND_SURF, 0);
  copyMissingWaveRecords(GRB_PER, LV_GND_SURF, 0);
}

//---------------------------------------------------------------------------------
void GribReader::FinishRecords() {
  // Keep a uniform forecast in its original order. Mixed scans must agree
  // before derived fields, the timeline or shared forecast grids use them.
  bool northward = false;
  bool southward = false;
  for (const auto& entry : mapGribRecords) {
    for (const auto* record : *entry.second) {
      northward |= record->getDj() > 0;
      southward |= record->getDj() < 0;
    }
    if (northward && southward) break;
  }
  if (northward && southward) {
    for (const auto& entry : mapGribRecords)
      for (auto* record : *entry.second) record->NormalizeLatitudeScan();
  }
  createListDates();
  if (resourceLimitExceeded) return;
  //    hoursBetweenRecords = computeHoursBeetweenGribRecords();
  // XXX should it be done after reading all files, rather than per file?
  if (getNumberOfGribRecords(GRB_WIND_GUST, LV_GND_SURF, 0) == 0) {
    for (auto date : setAllDates) {
      GribRecord* recX = getGribRecord(GRB_WIND_GUST_VX, LV_GND_SURF, 0, date);
      if (recX == nullptr) continue;

      GribRecord* recY = getGribRecord(GRB_WIND_GUST_VY, LV_GND_SURF, 0, date);
      if (recY == nullptr) continue;
      if (!RequireRecordSpace(*recX)) return;
      std::unique_ptr<GribRecord> rec(GribRecord::MagnitudeRecord(*recX, *recY));
      if (!rec) continue;
      rec->setDataType(GRB_WIND_GUST);
      if (!storeRecordInMap(rec.release())) return;
    }
  }
  //-----------------------------------------------------
  // Are dewpoint data in file ?
  // If no, compute it with Magnus-Tetens formula, if possible.
  //-----------------------------------------------------
  dewpointDataStatus = DATA_IN_FILE;
  if (getNumberOfGribRecords(GRB_DEWPOINT, LV_ABOV_GND, 2) != 0) return;

  dewpointDataStatus = NO_DATA_IN_FILE;
  if (getNumberOfGribRecords(GRB_HUMID_REL, LV_ABOV_GND, 2) == 0 ||
      getNumberOfGribRecords(GRB_TEMP, LV_ABOV_GND, 2) == 0)
    return;

  dewpointDataStatus = COMPUTED_DATA;
  for (auto iter : setAllDates) {
    time_t date = iter;
    GribRecord* recModel = getGribRecord(GRB_TEMP, LV_ABOV_GND, 2, date);
    if (recModel == nullptr) continue;

    // Crée un GribRecord avec les dewpoints calculés
    if (!RequireRecordSpace(*recModel)) return;
    std::unique_ptr<GribRecord> recDewpoint(new GribRecord(*recModel));
    recDewpoint->setDataType(GRB_DEWPOINT);
    for (zuint i = 0; i < (zuint)recModel->getNi(); i++) {
      for (zuint j = 0; j < (zuint)recModel->getNj(); j++) {
        double x, y;
        recModel->getXY(i, j, &x, &y);
        double dp = computeDewPoint(x, y, date);
        recDewpoint->setValue(i, j, dp);
      }
    }
    if (!storeRecordInMap(recDewpoint.release())) return;
  }
}

//---------------------------------------------------
int GribReader::getDewpointDataStatus(int /*levelType*/, int /*levelValue*/) {
  return dewpointDataStatus;
}

//---------------------------------------------------
int GribReader::getTotalNumberOfGribRecords() {
  int nb = 0;
  std::map<std::string, std::vector<GribRecord*>*>::iterator it;
  for (it = mapGribRecords.begin(); it != mapGribRecords.end(); it++) {
    nb += (*it).second->size();
  }
  return nb;
}

//---------------------------------------------------
std::vector<GribRecord*>* GribReader::getFirstNonEmptyList() {
  std::vector<GribRecord*>* ls = nullptr;
  std::map<std::string, std::vector<GribRecord*>*>::iterator it;
  for (it = mapGribRecords.begin(); ls == nullptr && it != mapGribRecords.end();
       it++) {
    if ((*it).second->size() > 0) ls = (*it).second;
  }
  return ls;
}

//---------------------------------------------------
int GribReader::getNumberOfGribRecords(int dataType, int levelType,
                                       int levelValue) {
  std::vector<GribRecord*>* liste =
      getListOfGribRecords(dataType, levelType, levelValue);
  if (liste != nullptr)
    return liste->size();
  else
    return 0;
}

//---------------------------------------------------------------------
std::vector<GribRecord*>* GribReader::getListOfGribRecords(int dataType,
                                                           int levelType,
                                                           int levelValue) {
  std::string key = GribRecord::makeKey(dataType, levelType, levelValue);
  if (mapGribRecords.find(key) != mapGribRecords.end())
    return mapGribRecords[key];
  else
    return nullptr;
}
//---------------------------------------------------------------------------
double GribReader::getTimeInterpolatedValue(int dataType, int levelType,
                                            int levelValue, double px,
                                            double py, time_t date) {
  GribRecord *before, *after;
  findGribsAroundDate(dataType, levelType, levelValue, date, &before, &after);
  return get2GribsInterpolatedValueByDate(px, py, date, before, after);
}

//------------------------------------------------------------------
void GribReader::findGribsAroundDate(int dataType, int levelType,
                                     int levelValue, time_t date,
                                     GribRecord** before, GribRecord** after) {
  // Cherche les GribRecord qui encadrent la date
  std::vector<GribRecord*>* ls =
      getListOfGribRecords(dataType, levelType, levelValue);
  *before = nullptr;
  *after = nullptr;
  zuint nb = ls->size();
  for (zuint i = 0; i < nb && *before == nullptr && *after == nullptr; i++) {
    GribRecord* rec = (*ls)[i];
    if (rec->getRecordCurrentDate() == date) {
      *before = rec;
      *after = rec;
    } else if (rec->getRecordCurrentDate() < date) {
      *before = rec;
    } else if (rec->getRecordCurrentDate() > date && *before != nullptr) {
      *after = rec;
    }
  }
}

//------------------------------------------------------------------
double GribReader::get2GribsInterpolatedValueByDate(double px, double py,
                                                    time_t date,
                                                    GribRecord* before,
                                                    GribRecord* after) {
  double val = GRIB_NOTDEF;
  if (before != nullptr && after != nullptr) {
    if (before == after) {
      val = before->getInterpolatedValue(px, py);
    } else {
      time_t t1 = before->getRecordCurrentDate();
      time_t t2 = after->getRecordCurrentDate();
      if (t1 == t2) {
        val = before->getInterpolatedValue(px, py);
      } else {
        double v1 = before->getInterpolatedValue(px, py);
        double v2 = after->getInterpolatedValue(px, py);
        if (v1 != GRIB_NOTDEF && v2 != GRIB_NOTDEF) {
          double k = fabs((double)(date - t1) / (t2 - t1));
          val = (1.0 - k) * v1 + k * v2;
        }
      }
    }
  }
  return val;
}

//---------------------------------------------------
// Premier GribRecord trouvé (pour récupérer la grille)
GribRecord* GribReader::getFirstGribRecord() {
  std::vector<GribRecord*>* ls = getFirstNonEmptyList();
  if (ls != nullptr) {
    return ls->at(0);
  } else {
    return nullptr;
  }
}
//---------------------------------------------------
// Premier GribRecord (par date) pour un type donné
GribRecord* GribReader::getFirstGribRecord(int dataType, int levelType,
                                           int levelValue) {
  std::set<time_t>::iterator it;
  GribRecord* rec = nullptr;
  for (it = setAllDates.begin(); rec == nullptr && it != setAllDates.end();
       it++) {
    time_t date = *it;
    rec = getGribRecord(dataType, levelType, levelValue, date);
  }
  return rec;
}
//---------------------------------------------------
// Délai en heures entre 2 records
// On suppose qu'il est fixe pour tout le fichier !!!
// NOT USED
double GribReader::computeHoursBeetweenGribRecords() {
  double res = 1;
  std::vector<GribRecord*>* ls = getFirstNonEmptyList();
  if (ls != nullptr) {
    time_t t0 = (*ls)[0]->getRecordCurrentDate();
    time_t t1 = (*ls)[1]->getRecordCurrentDate();
    res = fabs((double)(t1 - t0)) / 3600.0;
    if (res < 1) res = 1;
  }
  return res;
}
//---------------------------------------------------
GribRecord* GribReader::getGribRecord(int dataType, int levelType,
                                      int levelValue, time_t date) {
  std::vector<GribRecord*>* ls =
      getListOfGribRecords(dataType, levelType, levelValue);
  if (ls != nullptr) {
    // Cherche le premier enregistrement à la bonne date
    GribRecord* res = nullptr;
    zuint nb = ls->size();
    for (zuint i = 0; i < nb && res == nullptr; i++) {
      if ((*ls)[i]->getRecordCurrentDate() == date) res = (*ls)[i];
    }
    return res;
  } else {
    return nullptr;
  }
}

//-------------------------------------------------------
// Génère la liste des dates pour lesquelles des prévisions existent
void GribReader::createListDates() {  // Le set assure l'ordre et l'unicité des
                                      // dates
  setAllDates.clear();
  std::map<std::string, std::vector<GribRecord*>*>::iterator it;
  for (it = mapGribRecords.begin(); it != mapGribRecords.end(); it++) {
    std::vector<GribRecord*>* ls = (*it).second;
    for (zuint i = 0; i < ls->size(); i++) {
      setAllDates.insert(ls->at(i)->getRecordCurrentDate());
    }
  }
}

//-------------------------------------------------------
double GribReader::computeDewPoint(double lon, double lat, time_t now) {
  double diewpoint = GRIB_NOTDEF;

  GribRecord* recTempDiew = getGribRecord(GRB_DEWPOINT, LV_ABOV_GND, 2, now);
  if (recTempDiew != nullptr) {
    // GRIB file contains diew point data
    diewpoint = recTempDiew->getInterpolatedValue(lon, lat);
  } else {
    // Compute diew point with Magnus-Tetens formula
    GribRecord* recTemp = getGribRecord(GRB_TEMP, LV_ABOV_GND, 2, now);
    GribRecord* recHumid = getGribRecord(GRB_HUMID_REL, LV_ABOV_GND, 2, now);
    if (recTemp && recHumid) {
      double temp = recTemp->getInterpolatedValue(lon, lat);
      double humid = recHumid->getInterpolatedValue(lon, lat);
      if (temp != GRIB_NOTDEF && humid != GRIB_NOTDEF) {
        double a = 17.27;
        double b = 237.7;
        double t = temp - 273.15;
        double rh = humid;
        // if ( t>0 && t<60 && rh>0.01)
        {
          double alpha = a * t / (b + t) + log(rh / 100.0);
          diewpoint = b * alpha / (a - alpha);
          diewpoint += 273.15;
        }
      }
    }
  }
  return diewpoint;
}

//-------------------------------------------------------------------------------
// Lecture complète d'un fichier GRIB
//-------------------------------------------------------------------------------
void GribReader::openFile(const wxString fname) {
  wxArrayString paths;
  paths.Add(fname);
  const auto additional = xgrib::ForecastLimits(
      xgrib::MeasureForecastMemoryHeadroom(), retainedBytes);
  const auto total = [this](std::size_t available) {
    return retainedBytes + std::min(available, SIZE_MAX - retainedBytes);
  };
  OpenFiles(paths, {total(additional.regularBytes), total(additional.lambertBytes)},
            false);
}

void GribReader::OpenFiles(const wxArrayString& names,
                           xgrib::ForecastLoadLimits limits,
                           bool newestFile) {
  ok = false;
  auto budget = limits.regularBytes;
  byteBudget = budget;
  resourceLimitExceeded = false;
  plannedPeakBytes = 0;
  loadError.clear();
  loadWarning.clear();
  partialForecast = false;
  resampledLatitudes = false;
  openedFiles.Clear();
  std::vector<PlannedFile> files;
  std::vector<PlannedField> fields;
  std::vector<PlannedGrid> grids;
  bool skippedProjected = false;
  bool invalidGrid = false;
  std::uint64_t inventoryBytes = 0;
  try {
    if (retainedBytes > budget) throw grib_decode::BudgetExceeded{};
    for (const auto& name : names) {
      const auto start = fields.size();
      const auto inventoryStart = inventoryBytes;
      InputFile input(zu_open_wx(name, "rb", ZU_COMPRESS_NONE), &zu_close);
      if (!input) continue;
      unsigned char magic[3]{};
      const int read = zu_read(input.get(), magic, 3);
      if (read < 0) continue;
      if (read == 3 && !memcmp(magic, "BZh", 3))
        input.reset(zu_open_wx(name, "rb", ZU_COMPRESS_BZIP));
      else if (read >= 2 && magic[0] == 0x1f && magic[1] == 0x8b)
        input.reset(zu_open_wx(name, "rb", ZU_COMPRESS_GZIP));
      else
        zu_rewind(input.get());
      if (!input) continue;
      bool selected = false;
      {
        RecordStream stream(input.get());
        bool projected = false, hasKeptField = false;
        while (auto rec = stream.Next(true, budget - retainedBytes - inventoryBytes)) {
          auto* v2 = dynamic_cast<GribV2Record*>(rec.get());
          invalidGrid |= v2 && v2->InvalidGrid();
          projected |= v2 && v2->IsLambert();
          if (!rec->isOk()) break;
          std::size_t points;
          if (!grib_decode::gridSize(rec->getNi(), rec->getNj(), points)) break;
          PlannedField field;
          field.keep = KeepRecord(rec.get());
          field.sourceBytes = RecordBytes(points);
          field.scratch = v2 ? v2->DecodeScratch() : points * 20ull + 20 * 1024 * 1024;
          if (v2 && v2->IsLambert()) {
            field.projected = true;
            if (field.keep) {
              const auto& geometry = v2->ProjectionGrid();
              auto found = std::find_if(grids.begin(), grids.end(),
                  [&](const auto& g) { return g.projection.SourceGrid() == geometry; });
              field.grid = found - grids.begin();
              if (found == grids.end())
                grids.push_back({LambertProjection(geometry), {}, {}});
              if (!grids[field.grid].projection.TargetGrid(0.12).Count()) {
                field.keep = false;
                skippedProjected = true;
              } else {
                field.component = VectorComponent(rec->getDataType());
                field.gridRelative = v2->GridRelative();
                if (field.component) field.product = v2->ProductIdentity();
                if (field.gridRelative && (rec->getDataType() == GRB_WIND_DIR ||
                                           rec->getDataType() == GRB_CUR_DIR)) {
                  field.keep = false;
                  skippedProjected = true;
                }
              }
            }
          }
          hasKeptField |= field.keep;
          // Account for the field, pairing map and copies of the product keys.
          inventoryBytes += 1024ull + 2ull * field.product.capacity();
          if (retainedBytes + inventoryBytes > budget) throw grib_decode::BudgetExceeded{};
          fields.push_back(std::move(field));
        }
        if (projected && !stream.finished) {
          loadError = _("The projected GRIB is incomplete or uses an unsupported grid or encoding.");
          return;
        }
        if (hasKeptField) {
          partialForecast |= stream.incompleteMessage;
          zu_rewind(input.get());
          files.push_back({name, std::move(input), fields.size(),
                           projected, stream.finished});
          selected = true;
        }
        if (!selected) {
          fields.resize(start);
          inventoryBytes = inventoryStart;
        }
      }
      if (selected && newestFile) break;
    }
    if (files.empty()) {
      if (invalidGrid) {
        loadError = _("The GRIB grid definition is invalid or unsupported. xGRIB cannot place its values on the chart.");
        return;
      }
      loadError = skippedProjected ? _("The file contains no supported projected GRIB data.")
                                 : _("The file contains no usable GRIB data.");
      return;
    }

    // Pair in file order for either U/V order. Ambiguous duplicate components
    // are not paired. All identity comparisons precede any value allocation.
    using PairKey = std::tuple<std::size_t, int, bool, std::string>;
    std::map<PairKey, std::vector<std::size_t>> pairs;
    for (std::size_t i = 0; i < fields.size(); ++i) {
      const auto& field = fields[i];
      if (field.keep && field.component)
        pairs[{field.grid, std::abs(field.component), field.gridRelative, field.product}].push_back(i);
    }
    for (const auto& [identity, indices] : pairs) {
      if (indices.size() == 2 && fields[indices[0]].component == -fields[indices[1]].component) {
        fields[indices[0]].partner = indices[1];
        fields[indices[1]].partner = indices[0];
      } else {
        for (const auto i : indices) fields[i].keep = false;
        skippedProjected = true;
      }
    }
    pairs.clear();

    std::vector<bool> used(grids.size());
    for (const auto& f : fields)
      if (f.projected && f.keep) used[f.grid] = true;
    const bool needsResampling = std::any_of(used.begin(), used.end(),
                                             [](bool value) { return value; });
    if (needsResampling) budget = limits.lambertBytes;
    byteBudget = budget;
    // Preserve the established display resolution for Lambert forecasts
    // which already opened under the old policy. This is a tier preference;
    // a forecast may exceed it if the system can hold the coarser grid.
    constexpr std::uint64_t preferredConversionPeak = 512ull * 1024 * 1024;
    std::optional<double> preferredTier;
    std::optional<double> selectedTier;
    std::uint64_t selectedPeak = 0;
    for (const auto tier : {0.03, 0.06, 0.12}) {
      std::uint64_t maps = 0, meta = inventoryBytes + kScratchAllowance;
      bool valid = true;
      for (std::size_t i = 0; i < grids.size(); ++i) {
        if (!used[i]) continue;
        auto& g = grids[i];
        g.target = g.projection.TargetGrid(tier);
        valid &= g.target.Count() > 0;
        maps += g.target.Count() * sizeof(LambertMapping::Cell);
      }
      if (!valid) continue;
      std::uint64_t held = 0, stored = retainedBytes, peak = stored + maps + meta;
      for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto& f = fields[i];
        peak = std::max(peak, stored + maps + meta + held + f.scratch);
        if (!f.keep) continue;
        if (!f.projected) { stored += f.sourceBytes; continue; }
        if (f.partner != SIZE_MAX && f.partner > i) {
          held += f.sourceBytes;
          continue;
        }
        const auto bytes = RecordBytes(grids[f.grid].target.Count());
        const int count = f.partner == SIZE_MAX ? 1 : 2;
        peak = std::max(peak, stored + maps + meta + held + f.scratch +
                             count * bytes);
        if (count == 2) held -= fields[f.partner].sourceBytes;
        stored += count * bytes;
      }
      peak = std::max(peak, stored + maps + meta);
      selectedTier = tier;
      selectedPeak = peak;
      if (!needsResampling) break;
      if (peak - retainedBytes > preferredConversionPeak) continue;
      if (!preferredTier) preferredTier = tier;
      if (peak <= budget)
        break;
    }
    plannedPeakBytes = static_cast<std::size_t>(
        std::min<std::uint64_t>(selectedPeak, SIZE_MAX));
    if (!selectedTier || selectedPeak > budget) throw grib_decode::BudgetExceeded{};
    for (std::size_t i = 0; i < grids.size(); ++i)
      if (used[i]) grids[i].target = grids[i].projection.TargetGrid(*selectedTier);

    std::vector<std::unique_ptr<GribRecord>> pending(fields.size());
    std::size_t index = 0;
    std::uint64_t resident = retainedBytes;
    std::uint64_t mapBytes = 0;
    for (std::size_t i = 0; i < grids.size(); ++i)
      if (used[i]) mapBytes += grids[i].target.Count() * sizeof(LambertMapping::Cell);
    const auto overhead = mapBytes + inventoryBytes + kScratchAllowance;
    const auto appendDetails = [](wxString& details, const wxString& line) {
      if (details.empty()) details = line;
      else if (!details.Contains(line)) details += "\n" + line;
    };

    for (auto& source : files) {
      fileName = source.name;
      fileSize = zu_filesize(source.input.get());
      RecordStream stream(source.input.get());
      for (; index < source.end; ++index) {
        const auto& f = fields[index];
        auto rec = stream.Next(false, budget - resident - overhead);
        if (!rec || !rec->isOk()) {
          // Lambert files are loaded as a complete replacement. Preserve the
          // legacy behaviour for ordinary files with an unreadable tail.
          if (source.projected || source.complete) {
            loadError = _("The GRIB changed or could not be decoded completely.");
            return;
          }
          index = source.end;
          break;
        }
        if (!f.keep) continue;
        resident += f.sourceBytes;
        if (!f.projected) {
          const auto* v2 = dynamic_cast<const GribV2Record*>(rec.get());
          auto* v1 = dynamic_cast<const GribV1Record*>(rec.get());
          if ((v2 && v2->UsesLatitudeGrid()) || (v1 && v1->IsGaussian()))
            resampledLatitudes = true;
          if (!storeRecordInMap(rec.release())) return;
          continue;
        }
        auto* record = static_cast<GribV2Record*>(rec.get());
        auto& g = grids[f.grid];
        if (!record->IsLambert() || record->ProjectionGrid() != g.projection.SourceGrid() ||
            (f.component && record->ProductIdentity() != f.product)) {
          loadError = _("The projected GRIB changed while it was being loaded.");
          return;
        }
        if (f.partner != SIZE_MAX && (VectorComponent(record->getDataType()) != f.component ||
                                     record->GridRelative() != f.gridRelative)) {
          loadError = _("The projected GRIB changed while it was being loaded.");
          return;
        }
        if (f.partner != SIZE_MAX && f.partner > index) {
          pending[index] = std::move(rec);
          continue;
        }
        auto paired = f.partner == SIZE_MAX ? nullptr : std::move(pending[f.partner]);
        auto* other = static_cast<GribV2Record*>(paired.get());
        if (!g.mapping)
          g.mapping = std::make_unique<LambertMapping>(g.projection, g.target);
        const bool reverse = f.component < 0;
        const bool converted = g.mapping->Convert(reverse ? *other : *record,
                                                   reverse ? record : other);
        resident -= f.sourceBytes;
        if (other) resident -= fields[f.partner].sourceBytes;
        if (!converted) { skippedProjected = true; continue; }
        const auto& geometry = g.projection.SourceGrid();
        const auto details = wxString::Format(
            geometry.polar
                ? _("Polar stereographic forecast resampled to %.2f by %.2f degrees latitude/longitude (source grid %.3g by %.3g km).")
                : _("Lambert conformal forecast resampled to %.2f by %.2f degrees latitude/longitude (source grid %.3g by %.3g km)."),
            g.target.step, g.target.step, geometry.dx / 1000, geometry.dy / 1000);
        appendDetails(gridDetails, details);
        if (!storeRecordInMap(rec.release())) return;
        if (other && !storeRecordInMap(paired.release())) return;
        resident += RecordBytes(g.target.Count()) * (other ? 2 : 1);
      }
      openedFiles.Add(source.name);
    }
    for (auto& grid : grids) grid.mapping.reset();
    if (preferredTier && preferredTier != selectedTier && !gridDetails.empty())
      appendDetails(gridDetails, wxString::Format(
          _("Available forecast memory required a coarser grid than the preferred %.2f degree spacing."),
          *preferredTier));
    ok = getTotalNumberOfGribRecords() != 0;
    if (skippedProjected)
      loadWarning = _("Some projected GRIB fields could not be converted. They may use an unsupported grid or have missing or ambiguous vector components.");
    if (!ok) {
      loadError = skippedProjected ? loadWarning : _("The file contains no usable GRIB data.");
      return;
    }
    if (partialForecast)
      appendDetails(loadWarning, _("Incomplete forecast. A GRIB message could not be read. "
                                   "Only the preceding fields from that file are available."));
    if (resampledLatitudes)
      appendDetails(gridDetails, _("Gaussian or Mercator fields resampled to regular "
                                   "latitude/longitude using their original grid coordinates."));
    FinishRecords();
  } catch (const grib_decode::BudgetExceeded&) {
    resourceLimitExceeded = true;
    ok = false;
    loadError = plannedPeakBytes
        ? wxString::Format(_("The new GRIB needs approximately %.0f MiB to load. xGRIB has budgeted %.0f MiB for this load based on available memory."),
                           plannedPeakBytes / 1048576.0, budget / 1048576.0)
        : _("The new GRIB exceeds the available forecast memory budget.");
  }
}
