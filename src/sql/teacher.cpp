#include "sql/teacher.h"

#include <mysql++/mysql++.h>

#include <string>
#include <vector>

#include "Gradebook.h"
#include "Log.h"
#include "OpenTest.h"
#include "Student.h"
#include "Teacher.h"
#include "Test.h"

bool AA::Data::teacher::loadTestsForTeacher(const std::string& teacherId,
                                            std::vector<AA::Test>& out_tests,
                                            size_t page, size_t pageSize,
                                            size_t* out_totalCount,
                                            size_t* out_totalPages) {
  if (!m_conn.connected()) {
    AA::SaveErrorLog(
        "Database connection is inactive while trying to load teacher tests.");
    return false;
  }

  out_tests.clear();
  if (out_totalCount) *out_totalCount = 0;
  if (out_totalPages) *out_totalPages = 0;

  if (pageSize == 0) {
    return true;
  }

  const size_t safePage = (page > 0) ? page : 1;
  const size_t offset = (safePage - 1) * pageSize;

  try {
    // 1. Run SELECT COUNT(*) if the caller requested total count or total pages
    if (out_totalCount || out_totalPages) {
      mysqlpp::Query count_query = m_conn.query();
      count_query << "SELECT COUNT(*) AS total "
                  << "FROM tests t "
                  << "JOIN teachers th ON t.teacher_id = th.teacher_id "
                  << "JOIN schools s ON th.school_name = s.name "
                  << "WHERE t.teacher_id = " << mysqlpp::quote << teacherId;

      mysqlpp::StoreQueryResult count_res = count_query.store();
      if (!count_res || count_res.num_rows() == 0) {
        return false;
      }

      const size_t totalRows = static_cast<size_t>(count_res[0]["total"]);

      if (out_totalCount) {
        *out_totalCount = totalRows;
      }
      if (out_totalPages) {
        *out_totalPages =
            (totalRows == 0) ? 0 : (totalRows + pageSize - 1) / pageSize;
      }

      // Early exit: no matching tests exist, so skip the main SELECT query
      if (totalRows == 0) {
        return true;
      }
    }

    // 2. Fetch the requested page of tests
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
        << "WHERE t.teacher_id = " << mysqlpp::quote << teacherId
        << " ORDER BY t.creation_date DESC, t.test_id DESC"
        << " LIMIT " << pageSize << " OFFSET " << offset;

    mysqlpp::StoreQueryResult res = query.store();
    if (!res) return false;

    out_tests.reserve(res.num_rows());

    for (size_t i = 0; i < res.num_rows(); ++i) {
      // 3. Reconstruct Gradebook and School objects
      AA::Gradebook gradebook;
      gradebook.setName(res[i]["school_gradebook"].c_str());
      if (!res[i]["gradebook_url"].is_null()) {
        gradebook.setURL(res[i]["gradebook_url"].c_str());
      }
      if (!res[i]["gradebook_post_temp"].is_null()) {
        gradebook.setPostTemp(res[i]["gradebook_post_temp"].c_str());
      }

      AA::School school(res[i]["school_name"].c_str(),
                        res[i]["school_address"].c_str(), gradebook);

      // 4. Reconstruct Teacher object
      AA::Teacher teacher(res[i]["teacher_id"].c_str(),
                          res[i]["l_name"].c_str(), res[i]["f_name"].c_str(),
                          res[i]["email_addr"].c_str(), school);

      // 5. Map query row to SSQLS::tests
      SSQLS::tests test_row;
      test_row.test_id = res[i]["test_id"].c_str();
      test_row.name = res[i]["name"].c_str();
      test_row.teacher_id = res[i]["teacher_id"].c_str();
      test_row.creation_date = res[i]["creation_date"].c_str();
      test_row.subject = res[i]["subject"].c_str();
      test_row.description = res[i]["description"].c_str();
      test_row.level = res[i]["level"];

      // 6. Instantiate Test via fromSSQLS
      AA::Test test = AA::Test::fromSSQLS(test_row, teacher);
      test.setID(test_row.test_id);

      // 7. Load and attach questions/answers for this test
      mysqlpp::Query q_query = m_conn.query();
      q_query << "SELECT id, test_id, question, answer FROM test_questions "
              << "WHERE test_id = " << mysqlpp::quote << test_row.test_id
              << " ORDER BY id ASC";

      std::vector<SSQLS::test_questions> q_rows;
      q_query.storein(q_rows);

      TestVec questions;
      for (const auto& q_row : q_rows) {
        questions.push_back(AA::QandA::fromSSQLS(q_row));
      }
      test.setTest(questions);

      out_tests.push_back(test);
    }

    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Error loading tests for teacher: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::teacher::assignOpenTestToMultipleStudents(
    const std::vector<std::string>& studentIds, int openTestId) {
  if (studentIds.empty()) return true;
  if (!m_conn.connected()) return false;

  try {
    mysqlpp::Query query = m_conn.query();
    query << "INSERT INTO student_open_test_log (student_id, open_test_id) "
             "VALUES ";

    for (std::size_t i = 0; i < studentIds.size(); ++i) {
      if (i > 0) query << ", ";
      query << "(" << mysqlpp::quote << studentIds[i] << ", " << openTestId
            << ")";
    }

    query << " ON DUPLICATE KEY UPDATE open_test_id = VALUES(open_test_id)";

    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Batch open test assignment failed: ") +
                       query.error());
      return false;
    }

    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Batch open test assignment failed: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::teacher::loadOpenTestsForTeacher(
    const std::string& teacherId, std::vector<AA::OpenTest>& out_tests,
    size_t page, size_t pageSize, size_t* out_totalCount,
    size_t* out_totalPages) {
  if (!m_conn.connected()) {
    AA::SaveErrorLog(
        "Database connection is inactive while trying to load open tests.");
    return false;
  }

  out_tests.clear();
  if (out_totalCount) *out_totalCount = 0;
  if (out_totalPages) *out_totalPages = 0;

  if (pageSize == 0) {
    return true;
  }

  const size_t safePage = (page > 0) ? page : 1;
  const size_t offset = (safePage - 1) * pageSize;

  try {
    // 1. Run SELECT COUNT(*) if total count or total pages was requested
    if (out_totalCount || out_totalPages) {
      mysqlpp::Query count_query = m_conn.query();
      count_query << "SELECT COUNT(*) AS total "
                  << "FROM open_tests "
                  << "WHERE teacher_id = " << mysqlpp::quote << teacherId;

      mysqlpp::StoreQueryResult count_res = count_query.store();
      if (!count_res || count_res.num_rows() == 0) {
        return false;
      }

      const size_t totalRows = static_cast<size_t>(count_res[0]["total"]);

      if (out_totalCount) {
        *out_totalCount = totalRows;
      }
      if (out_totalPages) {
        *out_totalPages =
            (totalRows == 0) ? 0 : (totalRows + pageSize - 1) / pageSize;
      }

      // Early exit if the teacher has no open tests
      if (totalRows == 0) {
        return true;
      }
    }

    // 2. Fetch the requested page of open tests (with deterministic
    // tie-breaker)
    mysqlpp::Query query = m_conn.query();
    query << "SELECT id, test_id, teacher_id, creation_date, due_date, "
             "duration, status "
          << "FROM open_tests "
          << "WHERE teacher_id = " << mysqlpp::quote << teacherId
          << " ORDER BY creation_date ASC, id ASC"
          << " LIMIT " << pageSize << " OFFSET " << offset;

    mysqlpp::StoreQueryResult res = query.store();
    if (!res) {
      return false;
    }

    out_tests.reserve(res.num_rows());

    for (size_t i = 0; i < res.num_rows(); ++i) {
      int id = res[i]["id"];
      std::string testID = res[i]["test_id"].c_str();
      std::string tID = res[i]["teacher_id"].c_str();

      // Parse database strings into DT::Date
      DT::Date creationDate(res[i]["creation_date"].c_str());
      DT::Date dueDate(res[i]["due_date"].c_str());

      unsigned int duration = res[i]["duration"];
      std::string status = res[i]["status"].c_str();

      out_tests.emplace_back(id, testID, tID, creationDate, dueDate, duration,
                             status);
    }

    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Error loading open tests for teacher: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::teacher::closeOpenTest(int openTestId,
                                      const std::string& teacherId) {
  if (!m_conn.connected()) {
    AA::SaveErrorLog(
        "Database connection is inactive while trying to close an open test.");
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "DELETE FROM open_tests "
          << "WHERE id = " << openTestId;

    if (!teacherId.empty()) {
      query << " AND teacher_id = " << mysqlpp::quote << teacherId;
    }

    mysqlpp::SimpleResult res = query.execute();
    if (!res) {
      AA::SaveErrorLog("Failed to execute closeOpenTest query: " +
                       std::string(query.error()));
      return false;
    }

    return res.rows() > 0;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("MySQL++ exception in closeOpenTest: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::teacher::saveTeacherRoster(
    const std::string& teacherId,
    const std::vector<std::pair<std::string, unsigned int>>&
        studentPeriodPairs) {
  if (!m_conn.connected()) return false;

  mysqlpp::Transaction trans(m_conn);

  try {
    for (const auto& [studentId, period] : studentPeriodPairs) {
      mysqlpp::Query query = m_conn.query();
      query << "INSERT INTO teacher_roster (teacher_id, student_id, "
               "class_period) "
            << "VALUES (" << mysqlpp::quote << teacherId << ", "
            << mysqlpp::quote << studentId << ", " << period << ") "
            << "ON DUPLICATE KEY UPDATE "
            << "class_period = VALUES(class_period)";

      if (!query.execute()) {
        // Rollback occurs automatically if transaction is not committed
        return false;
      }
    }

    trans.commit();
    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Batch roster save failed: ") + e.what());
    return false;
  }
}

bool AA::Data::teacher::loadCredentials(const std::string& teacherId,
                                        std::string& out_salt,
                                        std::string& out_password) {
  if (!m_conn.connected() || teacherId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT salt, password FROM teachers WHERE teacher_id = "
          << mysqlpp::quote << teacherId;

    mysqlpp::StoreQueryResult res = query.store();
    if (!res || res.num_rows() == 0) {
      return false;
    }

    out_salt = res[0]["salt"].c_str();
    out_password = res[0]["password"].c_str();
    return true;
  } catch (const mysqlpp::Exception& e) {
    return false;
  }
}

bool AA::Data::teacher::saveCredentials(const std::string& teacherId,
                                        const std::string& salt,
                                        const std::string& password) {
  if (!m_conn.connected() || teacherId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "UPDATE teachers SET "
          << "salt = " << mysqlpp::quote << salt << ", "
          << "password = " << mysqlpp::quote << password
          << " WHERE teacher_id = " << mysqlpp::quote << teacherId;

    query.execute();
    return true;
  } catch (const mysqlpp::Exception& e) {
    return false;
  }
}

bool AA::Data::teacher::enrollStudentInClass(const std::string& teacherId,
                                             const std::string& studentId,
                                             unsigned int classPeriod) {
  if (!m_conn.connected()) return false;

  // Use a transaction to ensure foreign key lookups and inserts are safe
  mysqlpp::Transaction trans(m_conn);

  try {
    mysqlpp::Query query = m_conn.query();

    // Insert or update the enrollment mapping
    query
        << "INSERT INTO teacher_roster (teacher_id, student_id, class_period) "
        << "VALUES (" << mysqlpp::quote << teacherId << ", " << mysqlpp::quote
        << studentId << ", " << classPeriod
        << ") "  // Numbers don't require mysqlpp::quote
        << "ON DUPLICATE KEY UPDATE "
        << "class_period = VALUES(class_period)";

    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Failed to save student enrollment: ") +
                       query.error());
      return false;
    }

    trans.commit();
    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("Exception saving student enrollment: ") +
                     e.what());
    return false;
  }
}

bool AA::Data::teacher::removeStudentFromClass(const std::string& teacherId,
                                               const std::string& studentId,
                                               unsigned int classPeriod) {
  if (!m_conn.connected() || teacherId.empty() || studentId.empty()) {
    return false;
  }
  try {
    mysqlpp::Query query = m_conn.query();
    query << "DELETE FROM teacher_roster WHERE teacher_id = " << mysqlpp::quote
          << teacherId << " AND student_id = " << mysqlpp::quote << studentId
          << " AND class_period = " << classPeriod;
    query.execute();
    return query.affected_rows() > 0;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("removeStudentFromClass failed: ") + e.what());
    return false;
  }
}

bool AA::Data::teacher::assignOpenTestToStudent(const std::string& studentId,
                                                int openTestId) {
  if (!m_conn.connected()) {
    AA::SaveErrorLog(
        "Database connection is inactive while trying to assign open test.");
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();

    // Insert the relationship row.
    // student_id is a string (requires mysqlpp::quote), openTestId is an int
    // (does not).
    query
        << "INSERT INTO student_open_test_log (student_id, open_test_id) "
        << "VALUES (" << mysqlpp::quote << studentId << ", " << openTestId
        << ") "
        << "ON DUPLICATE KEY UPDATE "
        << "open_test_id = VALUES(open_test_id)";  // No-op update to prevent
                                                   // errors if already assigned

    if (!query.execute()) {
      AA::SaveErrorLog(std::string("Failed to assign open test to student: ") +
                       query.error());
      return false;
    }

    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(
        std::string("MySQL exception while assigning open test: ") + e.what());
    return false;
  }
}

bool AA::Data::teacher::loadTeacherByEmail(const std::string& email,
                                           AA::Teacher& out_teacher) const {
  if (!m_conn.connected() || email.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query
        << "SELECT th.teacher_id, th.l_name, th.f_name, th.email_addr, "
           "th.salt, th.password, th.school_name, "
           "s.name AS school_name_col, s.address AS school_address, "
           "s.gradebook AS school_gradebook, "
           "g.url AS gradebook_url, g.post_temp_script AS gradebook_post_temp "
        << "FROM teachers th "
        << "JOIN schools s ON th.school_name = s.name "
        << "LEFT JOIN gradebooks g ON s.gradebook = g.name "
        << "WHERE th.email_addr = " << mysqlpp::quote << email << " LIMIT 1";

    mysqlpp::StoreQueryResult res = query.store();
    if (!res || res.num_rows() == 0) {
      return false;
    }

    AA::Gradebook gradebook;
    gradebook.setName(res[0]["school_gradebook"].c_str());
    if (!res[0]["gradebook_url"].is_null()) {
      gradebook.setURL(res[0]["gradebook_url"].c_str());
    }
    if (!res[0]["gradebook_post_temp"].is_null()) {
      gradebook.setPostTemp(res[0]["gradebook_post_temp"].c_str());
    }

    AA::School school(res[0]["school_name_col"].c_str(),
                      res[0]["school_address"].c_str(), gradebook);

    out_teacher = AA::Teacher::fromSSQLS(res[0]);
    out_teacher.setSchool(school);
    return true;

  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("loadTeacherByEmail failed: ") + e.what());
    return false;
  }
}

bool AA::Data::teacher::loadRosterHelper(
    const std::string& teacherId, std::optional<unsigned int> classPeriod,
    std::vector<AA::Student>& out_roster) const {
  out_roster.clear();

  if (!m_conn.connected() || teacherId.empty()) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "SELECT r.student_id, "
          << "       r.class_period AS roster_period, "
          << "       s.email_addr, "
          << "       s.l_name, "
          << "       s.f_name, "
          << "       s.school_name, "
          << "       t.test_id, "
          << "       t.name AS test_name, "
          << "       st.grade, "
          << "       st.rcv_date "
          << "FROM teacher_roster r "
          << "INNER JOIN students s ON s.student_id = r.student_id "
          << "LEFT JOIN student_tests st ON st.student_id = r.student_id "
          << "LEFT JOIN tests t ON t.test_id = st.test_id "
          << "                  AND t.teacher_id = " << mysqlpp::quote
          << teacherId << " "
          << "WHERE r.teacher_id = " << mysqlpp::quote << teacherId << " ";

    if (classPeriod.has_value()) {
      query << "  AND r.class_period = " << *classPeriod << " ";
    }

    query << "ORDER BY r.class_period ASC, s.l_name ASC, s.f_name ASC, "
          << "         r.student_id ASC, st.id ASC";

    mysqlpp::StoreQueryResult res = query.store();
    if (!res) {
      return false;
    }

    std::unordered_map<std::string, std::size_t> indexByStudentId;
    indexByStudentId.reserve(res.num_rows());

    for (std::size_t i = 0; i < res.num_rows(); ++i) {
      const mysqlpp::Row& row = res[i];
      std::string studentId = row["student_id"].c_str();
      const auto period = static_cast<std::size_t>(
          static_cast<unsigned int>(row["roster_period"]));

      auto [it, inserted] =
          indexByStudentId.emplace(studentId, out_roster.size());
      if (inserted) {
        std::string email =
            row["email_addr"].is_null() ? "" : row["email_addr"].c_str();
        std::string lName =
            row["l_name"].is_null() ? "" : row["l_name"].c_str();
        std::string fName =
            row["f_name"].is_null() ? "" : row["f_name"].c_str();
        std::string schoolName =
            row["school_name"].is_null() ? "" : row["school_name"].c_str();

        AA::School school;
        school.setName(schoolName);

        out_roster.emplace_back(studentId, email, lName, fName, period, school);
      }

      // Check !test_name.is_null() so tests belonging to other teachers are
      // skipped
      if (!row["grade"].is_null() && !row["test_name"].is_null()) {
        std::string testId =
            row["test_id"].is_null() ? "" : row["test_id"].c_str();
        std::string testName = row["test_name"].c_str();
        const float grade = static_cast<float>(row["grade"]);
        std::string rcvDateStr =
            row["rcv_date"].is_null() ? "" : row["rcv_date"].c_str();

        out_roster[it->second].addTest(testId, testName, grade,
                                       DT::Date{rcvDateStr});
      }
    }

    return true;
  } catch (const mysqlpp::Exception& e) {
    AA::SaveErrorLog(std::string("loadRosterHelper failed: ") + e.what());
    out_roster.clear();
    return false;
  }
}

bool AA::Data::teacher::loadTeacherRoster(
    const std::string& teacherId, std::vector<AA::Student>& out_roster) const {
  return loadRosterHelper(teacherId, std::nullopt, out_roster);
}

bool AA::Data::teacher::loadRosterForPeriod(
    const std::string& teacherId, unsigned int classPeriod,
    std::vector<AA::Student>& out_roster) const {
  return loadRosterHelper(teacherId, classPeriod, out_roster);
}

bool AA::Data::teacher::updateStudentGrade(const std::string& teacherId,
                                           const std::string& studentId,
                                           const std::string& testId,
                                           float newGrade) {
  if (!m_conn.connected() || teacherId.empty() || studentId.empty() ||
      testId.empty() || newGrade < 0.0f || newGrade > 100.0f) {
    return false;
  }

  try {
    mysqlpp::Query query = m_conn.query();
    query << "UPDATE student_tests st "
          << "INNER JOIN teacher_roster tr ON st.student_id = tr.student_id "
          << "SET st.grade = " << newGrade << " "
          << "WHERE tr.teacher_id = " << mysqlpp::quote << teacherId << " "
          << "AND st.student_id = " << mysqlpp::quote << studentId << " "
          << "AND st.test_id = " << mysqlpp::quote << testId;

    mysqlpp::SimpleResult res = query.execute();
    if (!res) {
      return false;
    }

    if (res.rows() > 0) {
      return true;
    }

    // res.rows() == 0 may mean the grade was already equal to newGrade;
    // verify the record exists and belongs to this teacher's roster.
    mysqlpp::Query checkQuery = m_conn.query();
    checkQuery
        << "SELECT 1 FROM student_tests st "
        << "INNER JOIN teacher_roster tr ON st.student_id = tr.student_id "
        << "WHERE tr.teacher_id = " << mysqlpp::quote << teacherId << " "
        << "AND st.student_id = " << mysqlpp::quote << studentId << " "
        << "AND st.test_id = " << mysqlpp::quote << testId << " LIMIT 1";

    mysqlpp::StoreQueryResult checkRes = checkQuery.store();
    return checkRes && checkRes.num_rows() > 0;
  } catch (const mysqlpp::Exception&) {
    return false;
  }
}
