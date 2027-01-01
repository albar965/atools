/*****************************************************************************
* Copyright 2015-2025 Alexander Barthel alex@littlenavmap.org
*
* This program is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program.  If not, see <http://www.gnu.org/licenses/>.
*****************************************************************************/

#ifndef ATOOLS_FS_XP_NAVREADER_h
#define ATOOLS_FS_XP_NAVREADER_h

#include "fs/xp/xpreader.h"

#include <QHash>

namespace atools {

namespace geo {
class Pos;
}
namespace sql {
class SqlQuery;
}

namespace fs {

class NavDatabaseOptions;
class ProgressHandler;
class NavDatabaseErrors;

namespace common {
class AirportIndex;
}

namespace xp {

/*
 * Reads earth_nav.dat and writes to tables, vor, ndb, marker and ils.
 */

class XpNavReader :
  public atools::fs::xp::XpReader
{
public:
  XpNavReader(atools::sql::SqlDatabase& sqlDb, atools::fs::common::AirportIndex *airportIndexParam,
              const atools::fs::NavDatabaseOptions& opts, atools::fs::ProgressHandler *progressHandler,
              atools::fs::NavDatabaseErrors *navdatabaseErrors);
  virtual ~XpNavReader() override;

  XpNavReader(const XpNavReader& other) = delete;
  XpNavReader& operator=(const XpNavReader& other) = delete;

  virtual void read(const QStringList& line, const XpReaderContext& context) override;
  virtual void finish(const XpReaderContext& context) override;
  virtual void reset() override;

private:
  void initQueries();
  void deInitQueries();
  void writeVor(const QStringList& line, int curFileId, bool dmeOnly);
  void writeNdb(const QStringList& line, int curFileId, const XpReaderContext& context);
  void writeMarker(const QStringList& line, int curFileId, atools::fs::xp::NavRowCode rowCode);

  void writeIlsSbasGbas(const QStringList& line, atools::fs::xp::NavRowCode rowCode, const XpReaderContext& context);
  void updateIlsGlideslope(const QStringList& line);
  void updateIlsDme(const QStringList& line);
  void updateSbasGbasThreshold(const QStringList& line);
  void assignIlsGeometry(atools::sql::SqlQuery *query, const atools::geo::Pos& pos, float heading, float width);

  QChar ilsType(const QString& name, bool glideslope);

  const float ILS_FEATHER_WIDTH_DEG = 4.f;
  const float RNV_FEATHER_WIDTH_DEG = 8.f;

  int curVorId = 0, curNdbId = 0, curMarkerId = 0, curIlsId = 0;

  QString ilsName;

  /* Name for each ILS id. Needed to get the category when reading glideslopes */
  QHash<int, QString> ilsNames;

  atools::sql::SqlQuery *insertVorQuery = nullptr, *insertNdbQuery = nullptr,
                        *insertMarkerQuery = nullptr, *insertIlsQuery = nullptr,
                        *updateIlsGsTypeQuery = nullptr, *updateIlsDmeQuery = nullptr,
                        *updateSbasGbasThresholdQuery = nullptr;
  atools::fs::common::AirportIndex *airportIndex;

};

} // namespace xp
} // namespace fs
} // namespace atools

#endif // ATOOLS_FS_XP_NAVREADER_h
