/*****************************************************************************
* Copyright 2015-2026 Alexander Barthel alex@littlenavmap.org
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

#include "fs/xp/xpdatacompiler.h"

#include "fs/db/countryupdater.h"
#include "fs/navdatabaseoptions.h"
#include "fs/xp/xpfixreader.h"
#include "fs/xp/xpmorareader.h"
#include "fs/xp/xpairportmsareader.h"
#include "fs/xp/xpholdingreader.h"
#include "fs/xp/xpnavreader.h"
#include "fs/xp/xpairwayreader.h"
#include "fs/xp/xpairportreader.h"
#include "fs/xp/xpcifpreader.h"
#include "fs/xp/xpairspacereader.h"
#include "fs/xp/scenerypacks.h"
#include "fs/common/magdecreader.h"
#include "sql/sqldatabase.h"
#include "sql/sqlquery.h"
#include "sql/sqlutil.h"
#include "settings/settings.h"
#include "fs/xp/xpairwaypostprocess.h"
#include "fs/progresshandler.h"
#include "exception.h"
#include "atools.h"
#include "fs/common/airportindex.h"
#include "fs/common/metadatawriter.h"
#include "fs/navdatabaseerrors.h"

#include <QFileInfo>
#include <QDir>
#include <QDebug>
#include <QDateTime>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QQueue>

using atools::sql::SqlQuery;
using atools::sql::SqlUtil;
using atools::buildPathNoCase;
using atools::checkFile;
using atools::settings::Settings;
using atools::fs::common::MagDecReader;
using atools::fs::common::MetadataWriter;
using atools::fs::common::AirportIndex;
using atools::fs::xp::SceneryPack;
using atools::fs::xp::SceneryPacks;

namespace atools {
namespace fs {
namespace xp {

// Reports per large file
const static int NUM_REPORT_STEPS = 1000;
// Reports per smaller file
const static int NUM_REPORT_STEPS_SMALL = 100;

const static int NUM_REPORT_STEPS_CIFP = 2000;

/* Report progress twice a second */
const static int MIN_PROGRESS_REPORT_MS = 500;

// Check for correct CIFP file basenames
const static QRegularExpression CIFP_MATCH("^[A-Z0-9]{3,8}$");

// 1100 Version - data cycle 1709, build 20170910, metadata AwyXP1101. Copyright (c) 2017 Navdata Provider
static QRegularExpression CYCLE_MATCH("data\\s+cycle\\s+([0-9]+)");

XpDataCompiler::XpDataCompiler(sql::SqlDatabase& sqlDb, const NavDatabaseOptions& opts,
                               ProgressHandler *progressHandler, NavDatabaseErrors *navdatabaseErrors)
  : options(opts), db(sqlDb), progress(progressHandler), errors(navdatabaseErrors)
{
  // Build base for earth_fix.dat earth_awy.dat and earth_nav.dat - these files have to match and exist in the same folder
  basePath = buildBasePath(options, QString());

  qInfo() << Q_FUNC_INFO << "Using X-Plane data path" << basePath;

  airportIndex = new AirportIndex();

  airportReader = new XpAirportReader(db, airportIndex, options, progress, errors);
  moraReader = new XpMoraReader(db, options, progress, errors);
  airportMsaReader = new XpAirportMsaReader(db, airportIndex, options, progress, errors);
  holdingReader = new XpHoldingReader(db, airportIndex, options, progress, errors);
  fixReader = new XpFixReader(db, airportIndex, options, progress, errors);
  navReader = new XpNavReader(db, airportIndex, options, progress, errors);
  cifpReader = new XpCifpReader(db, airportIndex, options, progress, errors);
  airspaceReader = new XpAirspaceReader(db, options, progress, errors);
  airwayReader = new XpAirwayReader(db, options, progress, errors);
  airwayPostProcess = new XpAirwayPostProcess(db);
  metadataWriter = new MetadataWriter(db);
  magDecReader = new MagDecReader();
  countryUpdater = new atools::fs::db::CountryUpdater(options.getTimeZoneDatabase(), options.isVerbose());

  initQueries();
}

XpDataCompiler::~XpDataCompiler()
{
  close();
}

bool XpDataCompiler::writeBasepathScenery()
{
  metadataWriter->writeSceneryArea(options.getBasepath(), "X-Plane", ++curSceneryId);
  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthFix()
{
  QString path = buildPathNoCase({basePath, "earth_fix.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    if(readDataFile(path, 5, fixReader, UPDATE_CYCLE, NUM_REPORT_STEPS_SMALL))
      return true;
  }
  else
    throw Exception(tr("Default file \"%1\" not found").arg(path));

  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthMora()
{
  // Check Resources and Custom Data for file
  QString filepath = buildBasePath(options, "earth_mora.dat");

  if(checkFile(Q_FUNC_INFO, filepath))
  {
    // NO_FLAG - ignore AIRAC discrepancies
    if(readDataFile(filepath, 5, moraReader, NO_FLAG, NUM_REPORT_STEPS_SMALL))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthAirportMsa()
{
  // Check Resources and Custom Data for file
  QString filepath = buildBasePath(options, "earth_msa.dat");

  if(checkFile(Q_FUNC_INFO, filepath))
  {
    // NO_FLAG - ignore AIRAC discrepancies
    if(readDataFile(filepath, 5, airportMsaReader, NO_FLAG, NUM_REPORT_STEPS_SMALL))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthHolding()
{
  // Check Resources and Custom Data for file
  QString filepath = buildBasePath(options, "earth_hold.dat");

  if(checkFile(Q_FUNC_INFO, filepath))
  {
    // NO_FLAG - ignore AIRAC discrepancies
    if(readDataFile(filepath, 5, holdingReader, NO_FLAG, NUM_REPORT_STEPS_SMALL))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthAirway()
{
  QString path = buildPathNoCase({basePath, "earth_awy.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {

    if(readDataFile(path, 11, airwayReader, UPDATE_CYCLE, NUM_REPORT_STEPS_SMALL))
      return true;
  }
  else
    throw Exception(tr("Default file \"%1\" not found").arg(path));

  db.commit();
  return false;
}

bool XpDataCompiler::postProcessEarthAirway()
{
  if(progress->reportOther(tr("Post processing Airways")))
    return true;

  if(airwayPostProcess->postProcessEarthAirway())
    return true;

  db.commit();
  return false;
}

bool XpDataCompiler::compileEarthNav()
{
  QString path = buildPathNoCase({basePath, "earth_nav.dat"});
  if(checkFile(Q_FUNC_INFO, path))
  {
    if(readDataFile(path, 11, navReader, UPDATE_CYCLE, NUM_REPORT_STEPS_SMALL))
      return true;
  }
  else
    throw Exception(tr("Default file \"%1\" not found").arg(path));

  db.commit();
  return false;
}

bool XpDataCompiler::compileCustomApt()
{
  // X-Plane 11/Custom Scenery/KSEA Demo Area/Earth nav data/apt.dat
  // X-Plane 11/Custom Scenery/LFPG Paris - Charles de Gaulle/Earth Nav data/apt.dat
  const QStringList aptDatFiles = findCustomAptDatFiles(buildPathNoCase({options.getBasepath(), "Custom Scenery"}),
                                                        options, errors, progress, true /* verbose */, false /* userInclude */);
  for(const QString& aptdat : aptDatFiles)
  {
    // Only one progress report per file
    if(readDataFile(aptdat, 1, airportReader, IS_ADDON | READ_SHORT_REPORT, 1))
      return true;
  }
  db.commit();
  return false;
}

bool XpDataCompiler::compileUserIncludeApt()
{
  for(const QString& path : options.getDirIncludesGui())
  {
    // Find all apt.dat in the included folder
    const QStringList aptDatFiles = findCustomAptDatFiles(path, options, errors, progress, true /* verbose */, true /* userInclude */);
    for(const QString& aptdat : aptDatFiles)
    {
      // Only one progress report per file
      if(readDataFile(aptdat, 1, airportReader, IS_ADDON | READ_SHORT_REPORT, 1))
        return true;
    }
  }
  db.commit();
  return false;
}

bool XpDataCompiler::compileCustomGlobalApt()
{
  // X-Plane 11/Custom Scenery/Global Airports/Earth nav data/apt.dat
  QString path = buildPathNoCase({options.getBasepath(), "Custom Scenery", "Global Airports", "Earth nav data", "apt.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    if(readDataFile(path, 1, airportReader, xp::NO_FLAG, NUM_REPORT_STEPS))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileGlobalApt12()
{
  // X-Plane 12/Global Scenery/Global Airports/Earth nav data/apt.dat
  QString path = buildPathNoCase({options.getBasepath(), "Global Scenery", "Global Airports", "Earth nav data", "apt.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    if(readDataFile(path, 1, airportReader, xp::NO_FLAG, NUM_REPORT_STEPS))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileDefaultApt()
{
  // X-Plane 11/Resources/default scenery/default apt dat/Earth nav data/apt.dat (330 MB)
  QString defaultAptDat = buildPathNoCase(
    {options.getBasepath(), "Resources", "default scenery", "default apt dat", "Earth nav data", "apt.dat"});

  if(checkFile(Q_FUNC_INFO, defaultAptDat))
  {
    if(readDataFile(defaultAptDat, 1, airportReader, xp::NO_FLAG, NUM_REPORT_STEPS))
      return true;
  }
  else
    throw Exception(tr("Default file \"%1\" not found").arg(defaultAptDat));

  db.commit();
  return false;
}

bool XpDataCompiler::compileCifp()
{
  QStringList cifpFiles = findCifpFiles(options);
  cifpFiles.sort();

  int rowsPerStep = static_cast<int>(std::ceil(static_cast<float>(cifpFiles.size()) / static_cast<float>(NUM_REPORT_STEPS_CIFP)));
  int row = 0, steps = 0;

  for(const QString& file : std::as_const(cifpFiles))
  {
    if(options.isIncludedFilename(file))
    {
      if(readDataFile(file, 1, cifpReader, READ_CIFP | READ_SHORT_REPORT, 0))
        return true;

      if((row % rowsPerStep) == 0)
      {
        if(progress->reportOther(tr("Reading: %1").arg(atools::nativeCleanPath(file))))
          return true;

        steps++;
      }
      row++;
    }
  }

  // Consume remaining progress steps
  progress->increaseCurrent(NUM_REPORT_STEPS_CIFP - steps);

  db.commit();

  return false;
}

bool XpDataCompiler::compileAirspaces()
{
  const QStringList airspaceFiles = findAirspaceFiles(options);

  for(const QString& file : airspaceFiles)
  {
    if(options.isIncludedFilename(file))
    {
      // Only one progress report per file
      if(readDataFile(file, 1, airspaceReader, READ_AIRSPACE | READ_SHORT_REPORT, 1))
        return true;
    }
  }
  db.commit();

  return false;
}

bool XpDataCompiler::compileLocalizers()
{
  // X-Plane 11/Custom Scenery/Global Airports/Earth nav data/earth_nav.dat
  // X-Plane 12/Global Scenery/Global Airports/Earth nav data/earth_nav.dat
  QString path = buildPathNoCase({options.getBasepath(),
                                  options.getSimulatorType() == atools::fs::FsPaths::XPLANE_12 ? "Global Scenery" : "Custom Scenery",
                                  "Global Airports", "Earth nav data", "earth_nav.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    // Only one progress report per file
    if(readDataFile(path, 11, navReader, READ_LOCALIZERS | READ_SHORT_REPORT, 1))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileUserNav()
{
  QString path = buildPathNoCase({options.getBasepath(), "Custom Data", "user_nav.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    // One progress report per file
    if(readDataFile(path, 11, navReader, READ_USER | READ_SHORT_REPORT, 1))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileUserFix()
{
  QString path = buildPathNoCase({options.getBasepath(), "Custom Data", "user_fix.dat"});

  if(checkFile(Q_FUNC_INFO, path))
  {
    // One progress report per file
    if(readDataFile(path, 5, fixReader, READ_USER | READ_SHORT_REPORT, 1))
      return true;
  }

  db.commit();
  return false;
}

bool XpDataCompiler::compileMagDeclBgl()
{
  magDecReader->readFromWmm();
  magDecReader->writeToTable(db);
  db.commit();
  return false;
}

bool XpDataCompiler::readDataFile(const QString& filepath, int minColumns, XpReader *reader, atools::fs::xp::ContextFlags flags,
                                  int numReportSteps)
{
  QFile file;
  QTextStream stream;
  bool aborted = false;

  QString progressMsg = tr("Reading: %1").arg(atools::nativeCleanPath(filepath));
  QFileInfo fileinfo(filepath);

  if(!includeFile(fileinfo))
    return false;

  if(!options.isAddonGui(fileinfo))
    // Clear add-on flag if directory is excluded
    flags &= ~atools::fs::xp::IS_ADDON;

  int lineNum = 1, totalNumLines, fileVersion = 0;

  try
  {
    // Open file and read header - throws exception on error
    if(openFile(stream, file, filepath, flags, lineNum, totalNumLines, fileVersion))
    {
      XpReaderContext context;
      context.curFileId = curFileId;
      context.fileName = fileinfo.fileName();
      context.filePath = fileinfo.filePath();
      context.localPath = atools::nativeCleanPath(QDir(options.getBasepath()).relativeFilePath(fileinfo.path()));
      context.flags = flags | flagsFromOptions();
      context.fileVersion = fileVersion;
      context.magDecReader = magDecReader;
      context.countryUpdater = countryUpdater;

#ifdef DEBUG_INFORMATION
      if(!flags.testFlag(READ_CIFP))
        qDebug() << Q_FUNC_INFO
                 << "context.filePath" << context.filePath
                 << "context.localPath" << context.localPath;
#endif

      if(flags.testFlag(READ_SHORT_REPORT) && numReportSteps > 0)
      {
        // One progress report per file - otherwise numReportSteps
        if(progress->reportOther(progressMsg))
          return true;
      }

      if(flags.testFlag(READ_CIFP))
      {
        QString ident = QFileInfo(filepath).baseName().toUpper();
        if(!CIFP_MATCH.match(ident).hasMatch())
        {
          qWarning() << Q_FUNC_INFO << "CIFP file" << filepath << "has no valid name which should match airport ident";
          return aborted;
        }

        // Add additional information for procedure files
        context.cifpAirportIdent = QFileInfo(filepath).baseName().toUpper();
        context.cifpAirportId = airportIndex->getAirportId(context.cifpAirportIdent, true /* allIdents */);
      }

      QString line;
      QStringList fields;

      QElapsedTimer timer;
      timer.start();
      qint64 elapsed = timer.elapsed();

      int rowsPerStep = 0;

      if(numReportSteps > 0)
        rowsPerStep = static_cast<int>(std::ceil(static_cast<float>(totalNumLines) /
                                                 static_cast<float>(numReportSteps)));
      int row = 0, steps = 0;

      // Read lines
      while(!stream.atEnd() && line != "99")
      {
        line = stream.readLine().trimmed();

        if(!flags.testFlag(READ_SHORT_REPORT) && numReportSteps > 0)
        {
          if((row++ % rowsPerStep) == 0)
          {
            qint64 elapsed2 = timer.elapsed();

            // Update only every 500 ms - otherwise update only progress count
            bool silent = !(elapsed + MIN_PROGRESS_REPORT_MS < elapsed2);
            if(!silent)
              elapsed = elapsed2;
            steps++;
            if((aborted = progress->reportOther(progressMsg, -1, silent)) == true)
              break;
          }
        }

        if(flags.testFlag(READ_AIRSPACE) && !line.startsWith(QStringLiteral("AN")))
        {
          // Strip OpenAirport file comments except for airport names
          int idx = line.indexOf(QStringLiteral("*"));
          if(idx != -1)
            line = line.left(line.indexOf(QStringLiteral("*")));
        }
        else if(!flags.testFlag(READ_CIFP))
        {
          // Strip dat-file comments
          if(line.startsWith(QStringLiteral("#")))
            line.clear();
        }

        if(!line.isEmpty())
        {
          if(flags.testFlag(READ_CIFP))
            fields = line.split(QStringLiteral(","));
          else
            fields = line.simplified().split(QStringLiteral(" "));

          if(fields.size() >= minColumns)
          {
            if(flags.testFlag(READ_CIFP))
            {
              // Extract colon separated row code
              QString first = fields.takeFirst();
              QStringList rowCode = first.split(QStringLiteral(":"));
              if(rowCode.size() == 2)
              {
                fields.prepend(rowCode.at(1));
                fields.prepend(rowCode.at(0));
              }
            }
            context.lineNumber = lineNum;

            // Call writer
            reader->read(fields, context);
          }
        }
        lineNum++;
      }
      if(!aborted)
        reader->finish(context);

      file.close();

      if(!flags.testFlag(READ_SHORT_REPORT) && numReportSteps > 0)
        // Eat up any remaining progress steps
        progress->increaseCurrent(numReportSteps - steps);
    }
  }
  catch(std::exception& e)
  {
    if(errors != nullptr)
    {
      progress->reportError();
      errors->getSceneryErrors().first().appendFileError(SceneryFileError(fileinfo.filePath(), e.what(), lineNum));
      qWarning() << Q_FUNC_INFO << "Error in file" << fileinfo.filePath() << "line" << lineNum << ":" << e.what();
    }
    else
    {
      reader->reset();
      // Enrich error message and rethrow a new one
      throw atools::Exception(QStringLiteral("Caught exception in file \"%1\" in line %2. Message: %3").
                              arg(fileinfo.filePath()).arg(lineNum).arg(e.what()));
    }
  }
  reader->reset();
  return aborted;
}

bool XpDataCompiler::openFile(QTextStream& stream, QFile& filepath, const QString& filename, atools::fs::xp::ContextFlags flags,
                              int& lineNum, int& totalNumLines, int& fileVersion)
{
  bool retval = false;

  filepath.setFileName(filename);
  lineNum = 1;

  if(filepath.open(QIODevice::ReadOnly | QIODevice::Text))
  {
    stream.setDevice(&filepath);

    if(!(flags & READ_CIFP) && !(flags & READ_AIRSPACE))
    {
      // Read file header =============================
      // Skip empty lines which can appear in some malformed add-on airport files
      // Byte order identifier ===========
      QString line;
      do
      {
        line = stream.readLine().simplified();
        lineNum++;
      } while(line.isEmpty() && !stream.atEnd() && line != QStringLiteral("99"));
      qInfo() << Q_FUNC_INFO << line;

      // Metadata and copyright ===========
      do
      {
        line = stream.readLine().simplified();
        lineNum++;
      } while(line.isEmpty() && !stream.atEnd() && line != QStringLiteral("99"));
      qInfo() << Q_FUNC_INFO << line;

      QStringList fields = line.simplified().split(QStringLiteral(" "));
      if(!fields.isEmpty())
        fileVersion = fields.constFirst().toInt();

      if(!fields.isEmpty() && fileVersion < minFileVersion)
      {
        qWarning() << "Version of" << filename << "is" << fields.constFirst() << "but expected a minimum of" << minFileVersion;
        throw atools::Exception(QStringLiteral("Found file version %1. Minimum supported is %2.").arg(fields.constFirst()).arg(
                                  minFileVersion));
      }

      metadataWriter->writeFile(filename, QString(), curSceneryId, ++curFileId);
      progress->incNumFiles();
      retval = true;

      if(flags & UPDATE_CYCLE)
        updateAiracCycleFromHeader(line, filename, lineNum);

      qInfo() << Q_FUNC_INFO << "Counting lines for" << filename;
      qint64 pos = stream.pos();
      int lines = 0;
      while(!stream.atEnd())
      {
        line = stream.readLine();
        if(line == QStringLiteral("99"))
          break;
        lines++;
      }

      if(lines == 0)
      {
        qWarning() << Q_FUNC_INFO << "Empty file" << filepath.fileName();
        retval = false;
      }

      totalNumLines = lines;
      stream.seek(pos);
      qInfo() << Q_FUNC_INFO << "Num lines" << lines;
    }
    else
    {
      metadataWriter->writeFile(filename, QString(), curSceneryId, ++curFileId);
      progress->incNumFiles();
      retval = true;
    }
  }
  else
    throw atools::Exception("Cannot open file. Reason: " + filepath.errorString() + ".");

  return retval;
}

void XpDataCompiler::close()
{
  ATOOLS_DELETE_LOG(fixReader);
  ATOOLS_DELETE_LOG(moraReader);
  ATOOLS_DELETE_LOG(navReader);
  ATOOLS_DELETE_LOG(cifpReader);
  ATOOLS_DELETE_LOG(airspaceReader);
  ATOOLS_DELETE_LOG(airwayReader);
  ATOOLS_DELETE_LOG(airportReader);
  ATOOLS_DELETE_LOG(airportMsaReader);
  ATOOLS_DELETE_LOG(holdingReader);
  ATOOLS_DELETE_LOG(airwayPostProcess);
  ATOOLS_DELETE_LOG(airportIndex);
  ATOOLS_DELETE_LOG(magDecReader);
  ATOOLS_DELETE_LOG(metadataWriter);
  ATOOLS_DELETE_LOG(countryUpdater);

  deInitQueries();
}

QStringList XpDataCompiler::findCustomAptDatFiles(const QString& path, const atools::fs::NavDatabaseOptions& opts,
                                                  atools::fs::NavDatabaseErrors *navdatabaseErrors,
                                                  atools::fs::ProgressHandler *progressHandler, bool verbose, bool userInclude)
{
  QHash<QString, int> pathToPackIndex;
  QList<SceneryPack> packs;
  if(!userInclude)
  {
    // Read only apt.dat from scenery_packs.ini - Global Airports are excluded and read separately, disabled are included
    packs = loadFilepathsFromSceneryPacks(opts, progressHandler, navdatabaseErrors);

    if(verbose)
    {
      qDebug() << Q_FUNC_INFO << "scenery_packs.ini";
      for(const SceneryPack& pack : std::as_const(packs))
        qDebug() << pack;
    }

    // Create index for packs
    for(int i = 0; i < packs.size(); i++)
      pathToPackIndex.insert(packs.at(i).pathstr.toLower().remove("custom scenery/").remove('/'), i);
  }

  // Read all apt.dat files in the directory structure and exclude if disabled in scenery_packs.ini if flag is set
  // X-Plane 11/Custom Scenery/KSEA Demo Area/Earth nav data/apt.dat
  // X-Plane 11/Custom Scenery/LFPG Paris - Charles de Gaulle/Earth Nav data/apt.dat
  QStringList retval;

  // Include files on macOS since aliases are detected as files
#ifdef Q_OS_MACOS
  QDir::Filters filters = QDir::Dirs | QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
#else
  QDir::Filters filters = QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
#endif

  QFileInfoList entries;
  if(!userInclude)
    // No user defined path - read entries directly ====================
    entries = QDir(path, QString(), QDir::Name, filters).entryInfoList();
  else
  {
    // Read entries recursively for user added folder ===================
    QQueue<QFileInfo> queue;
    queue.enqueue(QFileInfo(path)); // Add intial path

    while(!queue.isEmpty())
    {
      const QFileInfo currentDir = queue.dequeue();
      if(atools::checkFile(Q_FUNC_INFO, QFileInfo(buildPathNoCase({currentDir.absoluteFilePath(), "Earth nav data", "apt.dat"})), false))
        // Folder contains airport - add to list and do not descent further
        entries.append(currentDir);
      else
      {
        // Folder does not contain airport - enqueue and descent further
        const QFileInfoList entryInfoList = QDir(currentDir.absoluteFilePath(), QString(), QDir::Name, filters).entryInfoList();
        for(const QFileInfo& fileinfo : entryInfoList)
          queue.enqueue(fileinfo);
      }
    }
#ifdef DEBUG_INFORMATION
    qDebug() << Q_FUNC_INFO << "User defined dir content" << entries;
#endif
  }

  for(QFileInfo fileinfo : std::as_const(entries))
  {
    QString name = fileinfo.fileName();
    fileinfo.setFile(atools::canonicalFilePath(fileinfo));

    // Ignore of the alias target is still a file on macOS
#ifdef Q_OS_MACOS
    if(fileinfo.isFile())
      continue;
#endif

    // Dir "KSEA Demo Area" or "LFPG Paris - Charles de Gaulle"
    if(name.compare("Global Airports", Qt::CaseInsensitive) == 0) // Should normally not appear here
      continue;

    // Exclude if disabled and user set read inactive - entries missing in the list are included
    if(!userInclude && !opts.isReadInactive())
    {
      int idx = pathToPackIndex.value(name.toLower(), -1);
      if(idx != -1 && packs.at(idx).disabled == true)
        continue;
    }

    const QFileInfo aptDat(buildPathNoCase({fileinfo.absoluteFilePath(), "Earth nav data", "apt.dat"}));

    if(!includeFile(opts, aptDat))
      continue;

    if(aptDat.exists() && aptDat.isFile())
      retval.append(aptDat.filePath());
  }

  if(verbose)
  {
    qDebug() << Q_FUNC_INFO << "All enabled custom scenery";
    for(const QString& str : retval)
      qDebug() << str;
  }

  return retval;
}

QStringList XpDataCompiler::findAirspaceFiles(const NavDatabaseOptions& opts)
{
  // Stock: .../X-Plane 12/Resources/default data/airspaces/airspace.txt
  // Navigraph overrides stock: .../X-Plane 12/Custom Data/airspaces/airspace.txt
  QStringList airspaceTxt = findFiles(opts, "airspaces", {"airspace.txt"},
                                      true /* makeUnique */, true /* scanCustom */, true /* scanResources */);

  // .../X-Plane 11/Resources/default data/airspaces/usa.txt
  QStringList airspaceOtherTxt = findFiles(opts, "airspaces", {"*.txt"},
                                           false /* makeUnique */, false /* scanCustom */, true /* scanResources */);

  // Remove stock and Navigraph airspace.txt from additional file list since these were read earlier
  airspaceOtherTxt.erase(std::remove_if(airspaceOtherTxt.begin(), airspaceOtherTxt.end(),
                                        [](const QString& airspaceFile) -> bool {
          return QFileInfo(airspaceFile).fileName().compare("airspace.txt", Qt::CaseInsensitive) == 0;
        }), airspaceOtherTxt.end());

  airspaceTxt.append(airspaceOtherTxt);
  return airspaceTxt;
}

QStringList XpDataCompiler::findCifpFiles(const NavDatabaseOptions& opts)
{
  return findFiles(opts, "CIFP", {"*.dat"}, true /* makeUnique */, true /* scanCustom */, true /* scanResources */);
}

QStringList XpDataCompiler::findFiles(const NavDatabaseOptions& opts, const QString& subdir, const QStringList& pattern, bool makeUnique,
                                      bool scanCustom, bool scanResources)
{
  QMap<QString, QFileInfo> entryMap;

  if(scanResources)
  {
    // Resources ==================================
    // Read all default entries
    QDir defaultDir(buildPathNoCase({opts.getBasepath(), "Resources", "default data", subdir}));
    QFileInfoList defaultEntries = defaultDir.entryInfoList(pattern, QDir::Files, QDir::NoSort);
    for(const QFileInfo& fileInfo : std::as_const(defaultEntries))
    {
      if(includeFile(opts, fileInfo))
        // Use upper case file name as key in hash to make unique
        entryMap.insert(makeUnique ? fileInfo.fileName().toUpper() : fileInfo.filePath(), fileInfo);
    }
  }

  if(scanCustom)
  {
    // Custom Scenery ==================================
    // Read custom entries and overwrite default
    // Simply read all found filess in the scenery directories
    QDir customDir(buildPathNoCase({opts.getBasepath(), "Custom Data", subdir}));
    QFileInfoList customEntries = customDir.entryInfoList(pattern, QDir::Files, QDir::NoSort);
    for(const QFileInfo& fileInfo : std::as_const(customEntries))
    {
      if(includeFile(opts, fileInfo))
        // Use upper case file name as key in hash to make unique
        entryMap.insert(makeUnique ? fileInfo.fileName().toUpper() : fileInfo.filePath(), fileInfo);
    }
  }

  QStringList retval;
  for(const QFileInfo& fileInfo : entryMap)
    retval.append(fileInfo.filePath());

  return retval;
}

int XpDataCompiler::calculateReportCount(ProgressHandler *progress, const NavDatabaseOptions& opts)
{
  FsPaths::SimulatorType sim = opts.getSimulatorType();

  int reportCount = 0;
  // Default or custom scenery files - required
  // earth_fix.dat earth_awy.dat earth_nav.dat earth_mora.dat
  reportCount += 4 * NUM_REPORT_STEPS_SMALL;
  const QString& basepath = opts.getBasepath();

  if(sim == atools::fs::FsPaths::XPLANE_11)
  {
    if(progress->reportOtherMsg(tr("Counting files for Resources ...")))
      return 0;

    // X-Plane 11/Resources/default scenery/default apt dat/Earth nav data/apt.dat ===================
    if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Resources", "default scenery", "default apt dat", "Earth nav data", "apt.dat"})))
      reportCount += NUM_REPORT_STEPS;

    if(progress->reportOtherMsg(tr("Counting files for Custom Scenery/Global Airports ...")))
      return 0;

    // X-Plane 11/Custom Scenery/Global Airports/Earth nav data/apt.dat ===================
    if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Custom Scenery", "Global Airports", "Earth nav data", "apt.dat"})))
      reportCount += NUM_REPORT_STEPS;
  }

  if(sim == atools::fs::FsPaths::XPLANE_12)
  {
    // =========================================
    // As of X-Plane 12, the airport data is located in "$X-Plane/Global Scenery/Global Airports/Earth nav data/apt.dat"
    // and is the one and only source for both scenery and GPS data
    if(progress->reportOtherMsg(tr("Counting files for Global Scenery/Global Airports ...")))
      return 0;

    // X-Plane 12/Global Scenery/Global Airports/Earth nav data/apt.dat
    if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Global Scenery", "Global Airports", "Earth nav data", "apt.dat"})))
      reportCount += NUM_REPORT_STEPS;
  }

  // Default or custom CIFP/$ICAO.dat - required from either "Resources" or "Custom Data"
  reportCount += NUM_REPORT_STEPS_CIFP;

  if(progress->reportOtherMsg(tr("Counting files for Airspaces ...")))
    return 0;

  reportCount += findAirspaceFiles(opts).count();

  // Custom Scenery ==============================================================
  if(progress->reportOtherMsg(tr("Counting files for Custom Scenery ...")))
    return 0;

  // X-Plane 11/Custom Scenery/KSEA Demo Area/Earth nav data/apt.dat
  // X-Plane 11/Custom Scenery/LFPG Paris - Charles de Gaulle/Earth Nav data/apt.dat
  reportCount += findCustomAptDatFiles(buildPathNoCase({basepath, "Custom Scenery"}), opts,
                                       false /* verbose */, false /* userInclude */).count();

  // earth_nav.dat localizers Custom Scenery/Global Airports/Earth nav data/earth_nav.dat (X-Plane 11)
  if(sim == atools::fs::FsPaths::XPLANE_11)
  {
    if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Custom Scenery", "Global Airports", "Earth nav data", "earth_nav.dat"})))
      reportCount++;
  }

  // Global Scenery ==============================================================
  // earth_nav.dat localizers Global Scenery/Global Airports/Earth nav data/earth_nav.dat (X-Plane 12)
  if(sim == atools::fs::FsPaths::XPLANE_12)
  {
    if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Global Scenery", "Global Airports", "Earth nav data", "earth_nav.dat"})))
      reportCount++;
  }

  // Custom Data ==============================================================
  if(progress->reportOtherMsg(tr("Counting files for Custom Data ...")))
    return 0;

  // user_nav.dat user_fix.dat $X-Plane/Custom Data/
  if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Custom Data", "user_nav.dat"})))
    reportCount++;
  if(checkFile(Q_FUNC_INFO, buildPathNoCase({basepath, "Custom Data", "user_fix.dat"})))
    reportCount++;

  // User defined folders ==============================================================
  if(progress->reportOtherMsg(tr("Counting files for User Included Path ...")))
    return 0;

  for(const QString& dirInclude : opts.getDirIncludesGui())
    reportCount += findCustomAptDatFiles(dirInclude, opts, false /* verbose */, true /* userInclude */).count();

  qDebug() << Q_FUNC_INFO << "=P=== X-Plane files" << reportCount;
  return reportCount;
}

QList<SceneryPack> XpDataCompiler::loadFilepathsFromSceneryPacks(const NavDatabaseOptions& opts,
                                                                 ProgressHandler *progressHandler,
                                                                 NavDatabaseErrors *navdatabaseErrors)
{
  qDebug() << Q_FUNC_INFO << "Reading scenery_packs.ini";
  QList<SceneryPack> entryMap;

  // Read X-Plane 11/Custom Scenery/scenery_packs.ini
  SceneryPacks sceneryPacks;
  sceneryPacks.read(opts.getBasepath());

  for(const SceneryPack& pack : sceneryPacks.getEntries())
  {
    if(pack.valid)
    {
      if(pack.globalAirports)
      {
        qInfo() << "Global airports path" << pack.filepath;
        continue;
      }

      QFileInfo fileInfo(pack.filepath);
      if(includeFile(opts, fileInfo))
        entryMap.append(pack);
    }
    else
    {
      // Disable error reporting for X-Plane 12 now since more changes can happen
      if(opts.getSimulatorType() == atools::fs::FsPaths::XPLANE_11)
      {
        if(progressHandler != nullptr)
          progressHandler->reportError();
        if(navdatabaseErrors != nullptr)
          navdatabaseErrors->getSceneryErrors().first().appendFileError(SceneryFileError(pack.filepath, pack.errorText, pack.errorLine));
      }

      qWarning() << Q_FUNC_INFO << "Error in file" << pack.filepath << "line" << pack.errorLine << ":" << pack.errorText;
    }
  }
  return entryMap;
}

void XpDataCompiler::updateAiracCycleFromHeader(const QString& header, const QString& filepath, int lineNum)
{
  // 1100 Version - data cycle 1709, build 20170910, metadata AwyXP1101. Copyright (c) 2017 Navdata Provider
  QRegularExpressionMatch match = CYCLE_MATCH.match(header);
  if(match.hasMatch())
  {
    QString c = match.captured(1);
    if(c.isEmpty())
    {
      progress->reportError();
      qWarning() << Q_FUNC_INFO << "Error in file" << filepath << "line" << lineNum
                 << ": AIRAC cycle in file is empty.";
      errors->getSceneryErrors().first().appendFileError(SceneryFileError(filepath, tr("AIRAC cycle in file is empty."), lineNum));
    }
    else if(airacCycle.isEmpty())
      airacCycle = c;
    else if(airacCycle != c)
    {
      progress->reportError();

      QString msg = tr("Found different AIRAC cycles across navdata files. "
                       "%1 and %2").arg(airacCycle, c);
      qWarning() << Q_FUNC_INFO << "Error in file" << filepath << "line" << lineNum << ": " << msg;
      errors->getSceneryErrors().first().appendFileError(SceneryFileError(filepath, msg, lineNum));
    }
  }
  else
  {
    qWarning() << Q_FUNC_INFO << "Error in file" << filepath << "line" << lineNum << ": AIRAC cycle not found in file.";
    progress->reportError();
    errors->getSceneryErrors().first().appendFileError(SceneryFileError(filepath, tr("AIRAC cycle not found in file."), lineNum));
  }
}

void XpDataCompiler::initQueries()
{
  deInitQueries();
  if(metadataWriter != nullptr)
    metadataWriter->initQueries();
}

void XpDataCompiler::deInitQueries()
{
  if(metadataWriter != nullptr)
    metadataWriter->deInitQueries();
}

QString XpDataCompiler::buildBasePath(const NavDatabaseOptions& opts, const QString& filename)
{
  QString basePath;
  QString customPath(buildPathNoCase({opts.getBasepath(), "Custom Data"}));
  QString defaultPath(buildPathNoCase({opts.getBasepath(), "Resources", "default data"}));

  qDebug() << Q_FUNC_INFO << "customPath" << customPath;
  qDebug() << Q_FUNC_INFO << "defaultPath" << defaultPath;

  if(filename.isEmpty())
  {
    // No filename given - determine default path
    if(includeFile(opts, QFileInfo(customPath)) &&
       checkFile(Q_FUNC_INFO, buildPathNoCase({customPath, "earth_fix.dat"})) &&
       checkFile(Q_FUNC_INFO, buildPathNoCase({customPath, "earth_awy.dat"})) &&
       checkFile(Q_FUNC_INFO, buildPathNoCase({customPath, "earth_nav.dat"})))
      basePath = customPath;
    else if(checkFile(Q_FUNC_INFO, buildPathNoCase({defaultPath, "earth_fix.dat"})) &&
            checkFile(Q_FUNC_INFO, buildPathNoCase({defaultPath, "earth_awy.dat"})) &&
            checkFile(Q_FUNC_INFO, buildPathNoCase({defaultPath, "earth_nav.dat"})))
      basePath = defaultPath;
    else
      throw atools::Exception(tr("Cannot find valid files for X-Plane navdata in either\n\"%1\" or\n\"%2\"\n\n"
                                 "Make sure that earth_fix.dat, earth_awy.dat and earth_nav.dat "
                                 "can be found in one of these paths.").
                              arg(customPath, defaultPath));
  }
  else
  {
    // Determine path for given file - return full filepath
    if(includeFile(opts, QFileInfo(customPath)) && checkFile(Q_FUNC_INFO, buildPathNoCase({customPath, filename})))
      basePath = customPath + atools::SEP + filename;
    else if(checkFile(Q_FUNC_INFO, buildPathNoCase({defaultPath, filename})))
      basePath = defaultPath + atools::SEP + filename;
  }
  qDebug() << Q_FUNC_INFO << "basePath" << basePath;

  return basePath;
}

atools::fs::xp::ContextFlags XpDataCompiler::flagsFromOptions()
{
  ContextFlags flags = NO_FLAG;
  flags |= (options.isIncludedNavDbObject(atools::fs::type::ILS) ? INCLUDE_ILS : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::VOR) ? INCLUDE_VOR : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::NDB) ? INCLUDE_NDB : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::MARKER) ? INCLUDE_MARKER : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::AIRPORT) ? INCLUDE_AIRPORT : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::APPROACH) ? INCLUDE_APPROACH : NO_FLAG);
  flags |= (options.isIncludedNavDbObject(atools::fs::type::APPROACHLEG) ? INCLUDE_APPROACHLEG : NO_FLAG);
  return flags;
}

bool XpDataCompiler::includeFile(const QFileInfo& fileinfo)
{
  return includeFile(options, fileinfo);
}

bool XpDataCompiler::includeFile(const NavDatabaseOptions& opts, const QFileInfo& fileinfo)
{
  if(!opts.isIncludedLocalPath(fileinfo.path()))
    // Excluded in configuration file
    return false;

  if(!opts.isIncludedGui(fileinfo))
    return false;

  return true;
}

} // namespace xp
} // namespace fs
} // namespace atools
