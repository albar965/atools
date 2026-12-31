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

#include "sql/sqlscript.h"

#include "sql/sqlexception.h"
#include "sql/sqlquery.h"
#include "sql/sqlrecord.h"

#include <QDebug>
#include <QFile>
#include <QTextStream>

namespace atools {

namespace sql {

SqlScript::SqlScript(SqlDatabase *sqlDb, bool verboseLogging)
  : db(sqlDb), verbose(verboseLogging)
{
}

SqlScript::SqlScript(SqlDatabase& sqlDb, bool verboseLogging)
  : db(&sqlDb), verbose(verboseLogging)
{

}

void SqlScript::executeScript(const QString& filename)
{
  QFile scriptFile(filename);
  if(scriptFile.open(QIODevice::Text | QIODevice::ReadOnly))
  {
    QTextStream scriptStream(&scriptFile);

    if(verbose)
    {
      qDebug() << "-- Running script ------------------------------------------";
      qDebug() << "--" << filename << "--";
    }

    executeScript(scriptStream);

    if(verbose)
      qDebug() << "-- Done ----------------------------------------------------";
  }
  else
    throw SqlException(db,
                       QStringLiteral("Cannot open script file \"%1\". Reason: %2.").arg(scriptFile.fileName(), scriptFile.errorString()));
  scriptFile.close();
}

void SqlScript::executeScript(QTextStream& script)
{
  QList<ScriptCmd> statements;
  parseSqlScript(script, statements);

  SqlQuery query(db);
  for(const ScriptCmd& cmd : std::as_const(statements))
  {
    if(verbose)
      qDebug().nospace() << cmd.lineNumber << ": " << QString(cmd.sql).replace('\n', ' ');

    query.exec(cmd.sql);

    if(verbose)
    {
      // Print affected rows if any ==============
      if(query.numRowsAffected() > 0)
        qDebug().nospace() << "[" << query.numRowsAffected() << "]";

      // Print query results ==============
      if(query.isSelect())
      {
        int row = 0;
        while(query.next())
        {
          QStringList rowValues, rowHeader;
          SqlRecord rec = query.record();

          if(row == 0)
          {
            for(int i = 0; i < rec.count(); i++)
              rowHeader += rec.fieldName(i);
            qDebug().noquote().nospace() << rowHeader.join(";");
          }

          for(int i = 0; i < rec.count(); i++)
          {
            QVariant val = rec.value(i);
            if(val.metaType() == QMetaType::fromType<QString>())
              rowValues += "\"" + val.toString() + "\"";
            else
              rowValues += val.toString();
          }

          qDebug().noquote().nospace() << rowValues.join(";");
          row++;

          if(row > 500)
          {
            qDebug() << "more ...";
            break;
          }
        }
      }
    }
  }
  query.finish();
}

void SqlScript::parseSqlScript(QTextStream& script, QList<ScriptCmd>& statements)
{
  QString line;
  QString currentStatement;
  bool isSingleString = false, isDoubleString = false, isBlockComment = false;
  int currentLine = 1;

  while(!script.atEnd())
  {
    QChar lastChar('\0');

    line = script.readLine();

    if(currentStatement.size() > 1 && !isSingleString && !isDoubleString)
      // Already appending to a statement -
      // so substitute the line end with a space
      currentStatement += " ";

    for(QChar currentChar : std::as_const(line))
    {
      if(currentChar == '-')
      {
        if(!isSingleString && !isDoubleString && !isBlockComment && lastChar == '-')
        {
          // Start of line comment: "--" - remove character from statement
          currentStatement.chop(1);
          // Stop reading this line
          break;
        }
        else if(!isBlockComment)
          // no comment at all - append character to statement
          currentStatement.append(currentChar);
      }
      else if(currentChar == '/')
      {
        if(!isSingleString && !isDoubleString && isBlockComment && lastChar == '*')
          // End of block comment
          isBlockComment = false;
        else if(!isBlockComment)
          // no comment at all - append character to statement
          currentStatement.append(currentChar);
      }
      else if(currentChar == '*')
      {
        if(!isSingleString && !isDoubleString && lastChar == '/')
        {
          // Start of block comment - remove character from statement
          currentStatement.chop(1);
          isBlockComment = true;
        }
        else if(!isBlockComment)
          // no comment at all - append character to statement
          currentStatement.append(currentChar);
      }
      else if(currentChar == '\'')
      {
        // Recognize string literals and ignore any comment character within
        if(!isBlockComment && !isDoubleString)
        {
          isSingleString = !isSingleString;
          currentStatement.append(currentChar);
        }
        else if(isDoubleString)
          currentStatement.append(currentChar);
      }
      else if(currentChar == '"')
      {
        // Recognize string literals and ignore any comment character within
        if(!isBlockComment && !isSingleString)
        {
          isDoubleString = !isDoubleString;
          currentStatement.append(currentChar);
        }
        else if(isSingleString)
          currentStatement.append(currentChar);
      }
      else if(currentChar == ';')
      {
        if(!isSingleString && !isDoubleString)
        {
          if(!isBlockComment)
          {
            // End of statement - reset all values
            statements.append(ScriptCmd({currentStatement, currentLine}));
            currentStatement.clear();
            isSingleString = false;
            isDoubleString = false;
            isBlockComment = false;
            lastChar = QChar('\0');
          }
        }
        else
          // A ";" in a string literal - append
          currentStatement.append(currentChar);
      }
      else if(!isBlockComment)
      {
        if(isSingleString || isDoubleString)
          // Add string literally
          currentStatement.append(currentChar);
        else if(!(currentChar == ' ' && lastChar == ' '))
          if(!(currentChar == ' ' && currentStatement.size() == 0))
            // Skip double and leading spaces
            currentStatement.append(currentChar);
      }
      lastChar = currentChar;
    }
    if(!currentStatement.isEmpty())
      // Add line end again for more readable statements in the database
      currentStatement.append('\n');
    currentLine++;
  }

  // Last statement without ";"
  if(!currentStatement.trimmed().isEmpty())
    statements.append(ScriptCmd({currentStatement, currentLine}));
}

} // namespace sql

} // namespace atools
