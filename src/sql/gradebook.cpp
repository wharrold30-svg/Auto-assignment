#include "sql/gradebook.h"

#include <string>
#include <vector>

#include "Gradebook.h"
#include "Log.h"
#include "School.h"

namespace {

AA::Gradebook loadGradebookByName(mysqlpp::Connection& conn,
                                  const std::string& gradebookName) {
  AA::Gradebook gb;
  if (gradebookName.empty()) {
    return gb;
  }

  mysqlpp::Query query = conn.query();
  query << "SELECT * FROM gradebooks WHERE name = " << mysqlpp::quote
        << gradebookName << " LIMIT 1";

  std::vector<SSQLS::gradebooks> rows;
  query.storein(rows);
  if (!rows.empty()) {
    gb = AA::Gradebook::fromSSQLS(rows.front());
  } else {
    gb.setName(gradebookName);
  }
  return gb;
}

AA::School schoolFromSSQLS(mysqlpp::Connection& conn,
                           const SSQLS::schools& row) {
  const std::string gbName(row.gradebook.c_str());
  AA::Gradebook gb = loadGradebookByName(conn, gbName);
  return AA::School::fromSSQLS(row, gb);
}

AA::Gradebook gradebookFromSchool(const AA::School& school) {
  return school.getGradebook();
}

}  // namespace

bool AA::Data::gradebook::loadAllGradeBooks(
    std::vector<std::pair<std::string, AA::Gradebook>>& out_gradeBooks) const {
  out_gradeBooks.clear();

  if (!m_conn.connected()) {
    AA::SaveErrorLog(
        "Database connection is inactive while loading all grade books.");
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT * FROM schools ORDER BY name ASC";

    std::vector<SSQLS::schools> rows;
    query.storein(rows);

    out_gradeBooks.reserve(rows.size());
    for (const auto& row : rows) {
      AA::School s = schoolFromSSQLS(m_conn, row);
      out_gradeBooks.emplace_back(s.getName(), gradebookFromSchool(s));
    }

    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception loading all grade books: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::gradebook::loadGradeBookForSchool(
    const std::string& schoolName, AA::Gradebook& out_gradeBook) const {
  out_gradeBook = AA::Gradebook{};

  if (!m_conn.connected() || schoolName.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT * FROM schools WHERE name = " << mysqlpp::quote
          << schoolName << " LIMIT 1";

    std::vector<SSQLS::schools> rows;
    query.storein(rows);
    if (rows.empty()) {
      return false;
    }

    AA::School s = schoolFromSSQLS(m_conn, rows.front());
    out_gradeBook = gradebookFromSchool(s);
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception loading grade book for school: ") +
                     e.what());
    return false;
  }
}

namespace {

std::string serializeGradeBook(const AA::Gradebook& gradeBook) {
  return gradeBook.getName();
}

}  // namespace

bool AA::Data::gradebook::updateGradeBookForSchool(
    const std::string& schoolName, const AA::Gradebook& gradeBook) {
  if (!m_conn.connected() || schoolName.empty()) {
    return false;
  }

  mysqlpp::Transaction trans(m_conn);

  try {
    const std::string serializedGradeBook = serializeGradeBook(gradeBook);

    if (!serializedGradeBook.empty()) {
      mysqlpp::Query gbQuery = m_conn.query();
      gbQuery << "INSERT INTO gradebooks (name, url, post_temp_script) VALUES ("
              << mysqlpp::quote << gradeBook.getName() << ", " << mysqlpp::quote
              << gradeBook.getURL() << ", " << mysqlpp::quote
              << gradeBook.getPostTemp() << ") "
              << "ON DUPLICATE KEY UPDATE "
              << "url = VALUES(url), "
              << "post_temp_script = VALUES(post_temp_script)";

      if (!gbQuery.execute()) {
        AA::SaveErrorLog(std::string("Failed upserting grade book: ") +
                         gbQuery.error());
        return false;
      }
    }

    mysqlpp::Query query = m_conn.query();
    query << "UPDATE schools SET gradebook = " << mysqlpp::quote
          << serializedGradeBook << " WHERE name = " << mysqlpp::quote
          << schoolName;

    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Failed updating grade book for school: ") +
                       query.error());
      return false;
    }

    trans.commit();
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception updating grade book for school: ") +
                     e.what());
    return false;
  }
}
