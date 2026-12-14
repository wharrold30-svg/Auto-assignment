// src/sql/test.cpp
#include "sql/test.h"

#include <mysql++/mysql++.h>

#include "Date.h"
#include "Gradebook.h"
#include "Log.h"
#include "OpenTest.h"

namespace {
AA::Test mapJoinedRowToTest(const mysqlpp::Row& row) {
  AA::Gradebook gradebook;
  if (!row["school_gradebook"].is_null()) {
    gradebook.setName(row["school_gradebook"].c_str());
  }
  if (!row["gradebook_url"].is_null()) {
    gradebook.setURL(row["gradebook_url"].c_str());
  }
  if (!row["gradebook_post_temp"].is_null()) {
    gradebook.setPostTemp(row["gradebook_post_temp"].c_str());
  }

  AA::School school(row["school_name"].c_str(), row["school_address"].c_str(),
                    gradebook);
  AA::Teacher teacher(row["teacher_id"].c_str(), row["l_name"].c_str(),
                      row["f_name"].c_str(), row["email_addr"].c_str(), school);

  SSQLS::tests test_row;
  test_row.test_id = row["test_id"].c_str();
  test_row.name = row["name"].c_str();
  test_row.teacher_id = row["teacher_id"].c_str();
  test_row.creation_date = row["creation_date"].c_str();
  test_row.subject = row["subject"].c_str();
  test_row.description = row["description"].c_str();
  test_row.level = row["level"];

  AA::Test loaded = AA::Test::fromSSQLS(test_row, teacher);
  loaded.setID(test_row.test_id);
  return loaded;
}

bool insertTestQuestions(mysqlpp::Connection& conn, const std::string& testId,
                         const AA::TestVec& questions) {
  for (const auto& qa : questions) {
    auto row = qa.toSSQLS();
    row.test_id = testId;
    mysqlpp::Query query = conn.query();
    query.insert(row);
    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Failed inserting test question: ") +
                       query.error());
      return false;
    }
  }
  return true;
}
}  // namespace
bool AA::Data::test::saveOpenTest(AA::OpenTest& openTest) {
  if (!m_conn.connected() || openTest.getTestID().empty()) return false;
  try {
    mysqlpp::Query query = m_conn.query();
    query << "INSERT INTO open_tests (test_id, teacher_id, creation_date, "
             "due_date, duration) "
          << "SELECT t.test_id, t.teacher_id, " << mysqlpp::quote
          << openTest.getCreationDate().toStringSql() << ", " << mysqlpp::quote
          << openTest.getDueDate().toStringSql() << ", "
          << openTest.getDuration() << " "
          << "FROM tests t "
          << "WHERE t.test_id = " << mysqlpp::quote << openTest.getTestID()
          << " LIMIT 1";

    const mysqlpp::SimpleResult res = query.execute();
    if (!res) {
      AA::SaveErrorLog(std::string("Failed to save open test: ") +
                       query.error());
      return false;
    }
    if (res.rows() == 0) {
      AA::SaveErrorLog("Failed to save open test: test_id not found");
      return false;
    }

    openTest.setID(static_cast<int>(res.insert_id()));
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception saving open test: ") + e.what());
    return false;
  }
}

bool AA::Data::test::loadOpenTestsByDateRange(
    const DT::Date& startDate, const DT::Date& endDate,
    std::vector<AA::OpenTest>& out_tests) const {
  if (!m_conn.connected()) return false;
  out_tests.clear();
  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT ot.id, ot.test_id, ot.creation_date, "
             "ot.due_date, ot.duration, "
          << "t.subject, t.name AS test_name, "
          << "CONCAT(th.f_name, ' ', th.l_name) AS teacher_name "
          << "FROM open_tests ot "
          << "JOIN tests t ON ot.test_id = t.test_id "
          << "JOIN teachers th ON ot.teacher_id = th.teacher_id "
          << "WHERE ot.due_date BETWEEN " << mysqlpp::quote
          << startDate.toStringSql() << " AND " << mysqlpp::quote
          << endDate.toStringSql() << " "
          << "ORDER BY ot.due_date ASC";

    mysqlpp::StoreQueryResult res = query.store();
    if (!res) {
      return false;
    }

    out_tests.reserve(res.num_rows());
    for (size_t i = 0; i < res.num_rows(); ++i) {
      AA::OpenTest record;
      record.setID(res[i]["id"]);
      record.setTestID(res[i]["test_id"].c_str());
      record.setCreationDate(DT::Date(res[i]["creation_date"].c_str()));
      record.setDueDate(DT::Date(res[i]["due_date"].c_str()));
      record.setDuration(res[i]["duration"]);
      record.setSubject(res[i]["subject"].c_str());
      record.setTestName(res[i]["test_name"].c_str());
      record.setTeacherName(res[i]["teacher_name"].c_str());
      out_tests.push_back(std::move(record));
    }
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Error loading open tests by date range: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::test::loadTestsPaginated(std::vector<AA::Test>& out_tests,
                                        size_t page, size_t pageSize,
                                        size_t* out_totalCount,
                                        size_t* out_totalPages,
                                        const std::string& subject,
                                        const std::string& excludeTeacherId) {
  if (!m_conn.connected()) return false;
  out_tests.clear();
  if (out_totalCount) *out_totalCount = 0;
  if (out_totalPages) *out_totalPages = 0;
  if (pageSize == 0) return true;

  const size_t safePage = (page > 0) ? page : 1;
  const size_t offset = (safePage - 1) * pageSize;

  auto appendFilters = [&](mysqlpp::Query& q) {
    bool hasWhere = false;
    if (!subject.empty()) {
      q << " WHERE t.subject = " << mysqlpp::quote << subject;
      hasWhere = true;
    }
    if (!excludeTeacherId.empty()) {
      q << (hasWhere ? " AND " : " WHERE ")
        << "t.teacher_id != " << mysqlpp::quote << excludeTeacherId;
    }
  };

  try {
    // 1. Total count
    if (out_totalCount || out_totalPages) {
      mysqlpp::Query count_query = m_conn.query();
      count_query << "SELECT COUNT(*) AS total FROM tests t";
      appendFilters(count_query);

      mysqlpp::StoreQueryResult count_res = count_query.store();
      if (!count_res || count_res.num_rows() == 0) return false;

      const size_t totalRows = static_cast<size_t>(count_res[0]["total"]);
      if (out_totalCount) *out_totalCount = totalRows;
      if (out_totalPages) {
        *out_totalPages =
            (totalRows == 0) ? 0 : (totalRows + pageSize - 1) / pageSize;
      }
      if (totalRows == 0) return true;
    }

    // 2. Fetch page
    mysqlpp::Query query = m_conn.query();
    query
        << "SELECT t.*, "
        << "th.l_name, th.f_name, th.email_addr, "
        << "s.name AS school_name, s.address AS school_address, "
        << "s.gradebook AS school_gradebook, "
        << "g.url AS gradebook_url, g.post_temp_script AS gradebook_post_temp "
        << "FROM tests t "
        << "JOIN teachers th ON t.teacher_id = th.teacher_id "
        << "JOIN schools s ON th.school_name = s.name "
        << "LEFT JOIN gradebooks g ON s.gradebook = g.name";
    appendFilters(query);
    query << " ORDER BY t.creation_date DESC, t.test_id DESC"
          << " LIMIT " << pageSize << " OFFSET " << offset;

    mysqlpp::StoreQueryResult res = query.store();
    if (!res) {
      return false;
    }

    out_tests.reserve(res.num_rows());
    for (size_t i = 0; i < res.num_rows(); ++i) {
      AA::Test loaded = mapJoinedRowToTest(res[i]);
      AA::TestVec questions;
      if (!loadTestQuestions(loaded.getTestID(), questions)) {
        return false;
      }
      loaded.setTest(std::move(questions));
      out_tests.push_back(std::move(loaded));
    }
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Error loading paginated tests: ") + e.what());
    return false;
  }
}
bool AA::Data::test::saveTestWithQuestions(const AA::Test& test) {
  if (!m_conn.connected() || test.getTestID().empty()) {
    return false;
  }

  mysqlpp::Transaction trans(m_conn);
  try {
    mysqlpp::Query testQuery = m_conn.query();
    testQuery.insert(test.toSSQLS());
    if (!testQuery.execute()) {
      AA::SaveErrorLog(std::string("Failed inserting test row: ") +
                       testQuery.error());
      return false;
    }

    if (!insertTestQuestions(m_conn, test.getTestID(), test.getTest())) {
      return false;
    }

    trans.commit();
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception saving test with questions: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::test::loadTestQuestions(const std::string& testId,
                                       TestVec& out_questions) const {
  out_questions.clear();
  if (!m_conn.connected() || testId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT id, test_id, question, answer FROM test_questions "
          << "WHERE test_id = " << mysqlpp::quote << testId << " "
          << "ORDER BY id ASC";

    std::vector<SSQLS::test_questions> rows;
    query.storein(rows);

    out_questions.reserve(rows.size());
    for (const auto& row : rows) {
      out_questions.push_back(AA::QandA::fromSSQLS(row));
    }
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception loading test questions: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::test::removeTestQuestions(const std::string& testId) {
  if (!m_conn.connected() || testId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "DELETE FROM test_questions WHERE test_id = " << mysqlpp::quote
          << testId;
    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Failed removing test questions: ") +
                       query.error());
      return false;
    }
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception removing test questions: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::test::loadTestWithQuestions(const std::string& testId,
                                           AA::Test& out_test) const {
  out_test.clear();
  if (!m_conn.connected() || testId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query
        << "SELECT t.*, "
        << "th.l_name, th.f_name, th.email_addr, "
        << "s.name AS school_name, s.address AS school_address, "
        << "s.gradebook AS school_gradebook, "
        << "g.url AS gradebook_url, g.post_temp_script AS gradebook_post_temp "
        << "FROM tests t "
        << "JOIN teachers th ON t.teacher_id = th.teacher_id "
        << "JOIN schools s ON th.school_name = s.name "
        << "LEFT JOIN gradebooks g ON s.gradebook = g.name "
        << "WHERE t.test_id = " << mysqlpp::quote << testId << " "
        << "LIMIT 1";

    mysqlpp::StoreQueryResult res = query.store();
    if (!res || res.num_rows() == 0) {
      return false;
    }

    AA::Test loaded = mapJoinedRowToTest(res[0]);
    AA::TestVec questions;
    if (!loadTestQuestions(testId, questions)) {
      return false;
    }

    loaded.setTest(std::move(questions));
    out_test = std::move(loaded);
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception loading test with questions: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::test::saveTestQuestions(const std::string& testId,
                                       const TestVec& questions) {
  if (!m_conn.connected() || testId.empty()) {
    return false;
  }

  mysqlpp::Transaction trans(m_conn);
  try {
    mysqlpp::Query delQuery = m_conn.query();
    delQuery << "DELETE FROM test_questions WHERE test_id = " << mysqlpp::quote
             << testId;
    if (!delQuery.execute()) {
      AA::SaveErrorLog(
          std::string("Failed clearing existing test questions: ") +
          delQuery.error());
      return false;
    }

    if (!insertTestQuestions(m_conn, testId, questions)) {
      return false;
    }

    trans.commit();
    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception saving test questions: ") +
                     e.what());
    return false;
  }
}
