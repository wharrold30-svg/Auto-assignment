#ifndef STUDENT_H
#define STUDENT_H

#include <algorithm>
#include <compare>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Date.h"
#include "School.h"
#include "nlohmann/json.hpp"
#include "sql/SSQLS.h"

namespace AA {
class Student {
 private:
  class test {
   private:
    std::string m_testID;
    std::string m_testName;
    float m_grade;
    DT::Date m_date;

   public:
    test() = default;
    test(const std::string tID, const std::string& tName, const float g,
         DT::Date d)
        : m_testID{tID}, m_testName{tName}, m_grade{g}, m_date{d} {}

    // getters
    const std::string& getTestName() const { return m_testName; }
    float getGrade() const { return m_grade; }
    const DT::Date& getDate() const { return m_date; }
    const std::string& getTestID() const { return m_testID; }

    std::partial_ordering operator<=>(const test& rhs) const {
      // First compare by test name
      if (!m_testID.empty()) {
        if (auto cmp = m_testID <=> rhs.m_testID; cmp != 0) {
          return cmp;
        }
      }
      if (auto cmp = m_testName <=> rhs.m_testName; cmp != 0) {
        return cmp;
      }
      // If names are equal, compare by date
      return m_date <=> rhs.m_date;
    }

    // 2. Equality operator == (Required explicitly when customizing <=>)
    bool operator==(const test& rhs) const {
      if (!m_testID.empty()) {
        return m_testID == rhs.m_testID;
      }
      return (m_testName == rhs.m_testName) && (m_date == rhs.m_date);
    }

    // 1. Serialize: test -> JSON
    friend void to_json(nlohmann::json& j, const test& t) {
      j = nlohmann::json{{"testName", t.m_testName},
                         {"grade", t.m_grade},
                         {"date", t.m_date},
                         {"testID", t.m_testID}};
    }

    // 2. Deserialize: JSON -> test
    friend void from_json(const nlohmann::json& j, test& t) {
      t.m_testName = j.value("testName", "");
      t.m_grade = j.value("grade", 0.0f);
      t.m_date = j.value("date", decltype(t.m_date){});
      t.m_testID = j.value("testID", "");
    }
  };  // test
  std::string m_studentID;
  std::string m_emailAddr;
  std::string m_lName;
  std::string m_fName;
  std::size_t m_classPeriod = 0;
  std::vector<test> m_tests;
  School m_school;

 public:
  Student() = default;
  Student(std::string_view studentID, std::string_view emailAddr,
          std::string_view lName, std::string_view fName,
          const std::size_t classPeriod, const School& school)
      : m_studentID{studentID},
        m_emailAddr{emailAddr},
        m_lName{lName},
        m_fName{fName},
        m_classPeriod{classPeriod},
        m_school{school} {}

  // getters
  inline const std::string& getStudentID() const { return m_studentID; }

  inline const std::string& getEmailAddr() const { return m_emailAddr; }
  inline const std::string& getLName() const { return m_lName; }
  inline const std::string& getFName() const { return m_fName; }

  inline std::string getName() const {
    return std::format("{} {}", getLName(), getFName());
  }

  inline std::string formatDisplayName() const {
    if (m_fName.empty()) {
      return m_lName;
    }
    return std::format("{}. {}", m_fName.front(), m_lName);
  }

  inline std::size_t getClassPeriod() const { return m_classPeriod; }
  inline const School& getSchool() const { return m_school; }
  inline const std::vector<test>& getTests() const { return m_tests; }

  // setters
  void setStudentID(std::string_view ID) { m_studentID = ID; }

  void setEmailAddr(std::string_view Addr) { m_emailAddr = Addr; }
  void setLName(std::string_view lName) { m_lName = lName; }
  void setFName(std::string_view fName) { m_fName = fName; }
  void setClassPeriod(const std::size_t period) { m_classPeriod = period; }
  void setSchool(const School& school) { m_school = school; }

  void addTest(const std::string& testname, const float grade,
               const DT::Date& date) {
    addTest("", testname, grade, date);
  }

  void addTest(const std::string& testID, const std::string& testname,
               float grade, const DT::Date& date) {
    m_tests.emplace_back(testID, testname, grade, date);
  }
  // clear the object
  void clear() { *this = Student{}; }

  // empty
  bool empty() const noexcept {
    return m_studentID.empty() && m_emailAddr.empty() && m_lName.empty() &&
           m_fName.empty() && m_classPeriod == 0 && m_tests.empty() &&
           m_school.empty();
  }

  // remove a test
  void removeTest(const std::string& tName, const DT::Date& d) {
    m_tests.erase(std::remove_if(m_tests.begin(), m_tests.end(),
                                 [&tName, &d](const test& t) {
                                   return (t.getTestName() == tName) &&
                                          (t.getDate() == d);
                                 }),
                  m_tests.end());
  }

  void removeTestByID(const std::string& testID) {
    m_tests.erase(std::remove_if(m_tests.begin(), m_tests.end(),
                                 [&testID](const test& t) {
                                   return (t.getTestID() == testID);
                                 }),
                  m_tests.end());
  }

  float calculateGPA() const {
    if (m_tests.empty()) {
      return 0.0f;
    }
    float gradeSum{0.0f};
    for (const auto& t : m_tests) {
      gradeSum += t.getGrade();
    }
    return gradeSum / m_tests.size();
  }
  // spaceshipand equal-to  operstors overload so thatstudents
  // are sorted based on their class period and name
  std::strong_ordering operator<=>(const Student& rhs) const {
    if (auto cmp = m_classPeriod <=> rhs.m_classPeriod; cmp != 0) return cmp;
    if (auto cmp = m_lName <=> rhs.m_lName; cmp != 0) return cmp;
    if (auto cmp = m_fName <=> rhs.m_fName; cmp != 0) return cmp;
    return m_studentID <=> rhs.m_studentID;
  }
  bool operator==(const Student& rhs) const {
    return m_classPeriod == rhs.m_classPeriod && m_studentID == rhs.m_studentID;
  }

  // When writing back to SSQLS, we extract the school's name for the foreign
  // key column
  SSQLS::students toSSQLS() const {
    SSQLS::students row;
    row.student_id = m_studentID;
    row.email_addr = m_emailAddr;
    row.l_name = m_lName;
    row.f_name = m_fName;
    row.class_period = static_cast<unsigned int>(m_classPeriod);
    row.school_name = m_school.getName();

    // Serialize std::vector<test> into a JSON string using nlohmann::json
    nlohmann::json j_tests = m_tests;
    // Note: Ensure your SSQLS::students definition includes a text field
    // matching this, or handle it accordingly in your Data repository layer.
    row.tests_json = j_tests.dump();

    return row;
  }

  static Student fromSSQLS(const SSQLS::students& row,
                           const School& school = School{}) {
    // 1. Deserialize tests_json string back into std::vector<Test>
    std::vector<test> tests;
    if (!row.tests_json.empty()) {
      nlohmann::json j = nlohmann::json::parse(row.tests_json, nullptr, false);
      if (!j.is_discarded() && j.is_array()) {
        tests = j.get<std::vector<test>>();
      }
    }

    // 2. Construct base student profile
    Student student(row.student_id, row.email_addr, row.l_name, row.f_name,
                    static_cast<std::size_t>(row.class_period), school);

    // 3. Attach the deserialized test vector
    student.m_tests = std::move(tests);
    return student;
  }

  // 1. Serialize: Student -> JSON
  friend void to_json(nlohmann::json& j, const Student& s) {
    j = nlohmann::json{{"studentID", s.m_studentID},
                       {"email", s.m_emailAddr},
                       {"lastName", s.m_lName},
                       {"firstName", s.m_fName},
                       {"classPeriod", s.m_classPeriod},
                       {"school", s.m_school},
                       {"tests", s.m_tests}};
  }

  // 2. Deserialize: JSON -> Student
  friend void from_json(const nlohmann::json& j, Student& s) {
    s.m_studentID = j.value("studentID", decltype(s.m_studentID){});
    s.m_emailAddr = j.value("email", "");
    s.m_lName = j.value("lastName", "");
    s.m_fName = j.value("firstName", "");
    s.m_classPeriod = j.value("classPeriod", decltype(s.m_classPeriod){});
    s.m_school = j.value("school", School{});
    s.m_tests = j.value("tests", decltype(s.m_tests){});
  }
};  // Student
inline std::size_t maxNameSize(
    const std::span<const Student> students) noexcept {
  std::size_t maxN{0};
  for (const auto& s : students) {
    maxN = std::max(maxN, s.getLName().size() + s.getFName().size() + 1);
  }
  return maxN;
}
inline std::size_t maxDisplayNameSize(
    const std::span<const Student> students) noexcept {
  std::size_t maxN{0};
  for (const auto& s : students) {
    const std::size_t len =
        s.getFName().empty() ? s.getLName().size() : s.getLName().size() + 3;
    maxN = std::max(maxN, len);
  }
  return maxN;
}
}  // namespace AA

inline std::ostream& operator<<(std::ostream& os, const AA::Student& student) {
  os << std::format("{}\n{}\n{}\n{}\n{}\n", student.getStudentID(),
                    student.getEmailAddr(), student.getName(),
                    student.getClassPeriod(), student.getSchool().getName());
  return os;
}
#endif
