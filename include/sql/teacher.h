#ifndef SQL_TEACHER_H
#define SQL_TEACHER_H

#include <mysql++/mysql++.h>

#include <string>
#include <utility>
#include <vector>

#include "OpenTest.h"
#include "Student.h"
#include "Teacher.h"
#include "Test.h"
#include "sql/DataBase.h"

namespace AA {
namespace Data {
class teacher : public DataBase<teacher, AA::Teacher> {
 private:
  bool loadRosterHelper(const std::string& teacherId,
                        std::optional<unsigned int> classPeriod,
                        std::vector<AA::Student>& out_roster) const;

 public:
  teacher(mysqlpp::Connection& conn) : DataBase<teacher, AA::Teacher>{conn} {}
  teacher(const teacher&) = delete;
  teacher& operator=(const teacher&) = delete;
  teacher(const teacher&&) = delete;
  teacher& operator=(const teacher&&) = delete;
  ~teacher() = default;

  virtual std::string getTableName() const override { return "teachers"; }

  bool loadCredentials(const std::string& teacherId, std::string& out_salt,
                       std::string& out_password);

  bool saveCredentials(const std::string& teacherId, const std::string& salt,
                       const std::string& password);

  bool loadTestsForTeacher(const std::string& teacherId,
                           std::vector<AA::Test>& out_tests, size_t page = 1,
                           size_t pageSize = 10,
                           size_t* out_totalCount = nullptr,
                           size_t* out_totalPages = nullptr);

  bool loadOpenTestsForTeacher(const std::string& teacherId,
                               std::vector<AA::OpenTest>& out_tests,
                               size_t page = 1, size_t pageSize = 10,
                               size_t* out_totalCount = nullptr,
                               size_t* out_totalPages = nullptr);

  bool closeOpenTest(int openTestId, const std::string& teacherId = "");

  bool assignOpenTestToStudent(const std::string& studentId, int openTestId);

  bool assignOpenTestToMultipleStudents(
      const std::vector<std::string>& studentIds, int openTestId);

  bool loadTeacherRoster(const std::string& teacherId,
                         std::vector<Student>& out_roster) const;

  bool loadRosterForPeriod(const std::string& teacherId,
                           unsigned int classPeriod,
                           std::vector<Student>& out_studentIds) const;

  bool saveTeacherRoster(
      const std::string& teacherId,
      const std::vector<std::pair<std::string, unsigned int>>&
          studentPeriodPairs);

  bool enrollStudentInClass(const std::string& teacherId,
                            const std::string& studentId,
                            unsigned int classPeriod);

  bool removeStudentFromClass(const std::string& teacherId,
                              const std::string& studentId,
                              unsigned int classPeriod);

  bool loadTeacherByEmail(const std::string& email,
                          AA::Teacher& out_teacher) const;

  bool updateStudentGrade(const std::string& teacherId,
                          const std::string& studentId,
                          const std::string& testId, float newGrade);

};  // teacher
}  // namespace Data
}  // namespace AA
#endif
