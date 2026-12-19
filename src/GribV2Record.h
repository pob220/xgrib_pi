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
 * GRIB Version 2 Record Implementation
 *
 * Implements record handling for the GRIB2 format, which is the modern standard
 * for meteorological data distribution. GRIB2 provides enhanced capabilities
 * and flexibility compared to GRIB1, such as support for variable-length
 * sections, data compression, ensemble forecast data and more coordinate system
 * options.
 */
#ifndef GRIBV2RECORD_H
#define GRIBV2RECORD_H

#include <iostream>
#include <cmath>

#include "zuFile.h"
#include "GribRecord.h"
#include "LambertGrid.h"
#include <string>

class GRIBMessage;

zuchar GribV2DataTypeForParameter(int productDiscipline, int dataCat,
                                  int dataNum);

//----------------------------------------------
class GribV2Record : public GribRecord {
public:
  static constexpr std::size_t GRIB_V2_UNLIMITED = static_cast<std::size_t>(-1);
  GribV2Record(ZUFILE* file, int id_, bool metadataOnly = false,
               std::size_t budget = GRIB_V2_UNLIMITED);
  GribV2Record(const GribRecord& rec);
  GribV2Record(const GribV2Record& rec);
  GribV2Record& operator=(const GribV2Record& rec);
  GribV2Record& operator=(const GribRecord& rec);
  GribV2Record() { grib_msg = 0; }

  ~GribV2Record();

  // return a new record for next data set
  GribV2Record* GribV2NextDataSet(ZUFILE* file, int id_);
  bool hasMoreDataSet() const;
  std::unique_ptr<GribV2Record> TakeContinuation(int nextId);
  void ReadNextDataSet(ZUFILE* file, std::size_t budget);
  bool HasMessageHeader() const { return hasMessageHeader; }
  bool InvalidGrid() const { return invalidGrid; }
  bool UsesLatitudeGrid() const { return gridType == 10 || gridType == 40; }

  bool IsLambert() const { return lambert.nx != 0; }
  const LambertGrid& ProjectionGrid() const { return lambert; }
  bool GridRelative() const { return gridRelative; }
  const std::string& ProductIdentity() const { return productIdentity; }
  std::size_t DecodeScratch() const { return decodeScratch; }
  void SetRegularGrid(const RegularGrid& grid, std::unique_ptr<double[]> values);

private:
  zuint periodSeconds(zuchar unit, zuint P1, zuint P2, zuchar range);
  void readDataSet(ZUFILE* file);
  class GRIBMessage* grib_msg;
  LambertGrid lambert;
  std::string productIdentity;
  std::size_t decodeScratch{};
  std::size_t availableBytes{GRIB_V2_UNLIMITED};
  bool metadataOnly{};
  bool hasMessageHeader{};
  bool invalidGrid{};
  bool gridRelative{};

  //-----------------------------------------
  void translateDataType();  // adapte les codes des différents centres météo

  //---------------------------------------------
  // SECTION 0: THE INDICATOR SECTION (IS)
  //---------------------------------------------
  zuint fileOffset0;
  zuint seekStart, totalSize;
  // zuchar editionNumber;

  // SECTION 1: THE PRODUCT DEFINITION SECTION (PDS)
  zuint fileOffset1;
  zuint sectionSize1;
  zuchar tableVersion;
  zuchar data1[28];
  bool hasGDS;
  // bool   hasBMS;
  double decimalFactorD;
  // SECTION 2: THE GRID DESCRIPTION SECTION (GDS)
  zuint fileOffset2;
  zuint sectionSize2;
  // SECTION 3: BIT MAP SECTION (BMS)
  zuint fileOffset3;
  zuint sectionSize3;
  // zuchar *BMSbits;
  // SECTION 4: BINARY DATA SECTION (BDS)
  int productTemplate;
  int productDiscipline;
  int gridTemplateNum;
  int dataCat;
  int dataNum;

  zuint fileOffset4;
  zuint sectionSize4;
  zuchar unusedBitsEndBDS;
  bool isGridData;  // not spherical harmonics
  bool isSimplePacking;
  bool isFloatValues;
  int scaleFactorE;
  double scaleFactorEpow2;
  double refValue;
  zuint nbBitsInPack;
  // SECTION 5: END SECTION (ES)

  //---------------------------------------------
  // Data Access
  //---------------------------------------------
  bool readGribSection0_IS(ZUFILE* file, bool b_skip_initial_GRIB);
};

#endif
