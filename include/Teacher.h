#ifndef TEACHER_H
#define TEACHER_H
#include <algorithm>
#include <compare>
#include <format>
#include <span>
#include <string>
#include <string_view>

#include "School.h"
#include "nlohmann/json.hpp"
#include "sql/SSQLS.h"

namespace AA {
class Teacher {
 private:
  std::string m_lName;
  std::string m_fName;
  std::string m_teacherID;
  std::string m_emailAddr;
  School m_school;

 public:
  Teacher() = default;
  Teacher(std::string_view lName, std::string_view fName,
          std::string_view teacherID, std::string_view emailAddr,
          const School& school)
      : m_lName{lName},
        m_fName{fName},
        m_teacherID{teacherID},
        m_emailAddr{emailAddr},
        m_school{school} {}

  // getters
  inline const std::string& getLName() const { return m_lName; }
  inline const std::string& getFName() const { return m_fName; }
  inline const std::string& getTeacherID() const { return m_teacherID; }
  inline const std::string& getEmailAddr() const { return m_emailAddr; }
  inline const std::string getName() const { return m_lName + ", " + m_fName; }
  inline const School& getSchool() const { return m_school; }
  inline std::string formatDisplayName() const {
    if (m_fName.empty()) {
      return m_lName;
    }
    return std::format("{}. {}", m_fName.front(), m_lName);
  }

  // setters
  void setLName(std::string_view lName) { m_lName = lName; }
  void setFName(std::string_view fName) { m_fName = fName; }
  void setEmailAddr(std::string_view emailAddr) { m_emailAddr = emailAddr; }
  void setTeacherID(std::string_view teacherID) { m_teacherID = teacherID; }
  void setSchool(const School& school) { m_school = school; }

  // clear
  inline void clear() { *this = Teacher{}; }

  // empty
  bool empty() const noexcept {
    return m_lName.empty() && m_fName.empty() && m_teacherID.empty() &&
           m_emailAddr.empty() && m_school.empty();
  }

  // spaceship operator overload sothat teacher objects are ordered according to
  // their name, school, and email address in that order
  std::strong_ordering operator<=>(const Teacher& rhs) const {
    if (const auto ret{m_lName <=> rhs.m_lName}; ret != 0) {
      return ret;
    }
    if (const auto ret{m_fName <=> rhs.m_fName}; ret != 0) {
      return ret;
    }
    if (const auto ret{m_school <=> rhs.m_school}; ret != 0) {
      return ret;
    }
    return m_emailAddr <=> rhs.m_emailAddr;
  }

  // equal-to operator overloads so that two teacher objects are equal if
  // theybhabe the same school, email address, and teacher ID
  bool operator==(const Teacher& rhs) const {
    return m_teacherID == rhs.m_teacherID && m_emailAddr == rhs.m_emailAddr &&
           m_school == rhs.m_school;
  }

  // mapping to SSQLS
  SSQLS::teachers toSSQLS() const {
    SSQLS::teachers row;
    row.teacher_id = m_teacherID;
    row.l_name = m_lName;
    row.f_name = m_fName;
    row.email_addr = m_emailAddr;
    row.school_name = m_school.getName();
    return row;
  }

  static Teacher fromSSQLS(const SSQLS::teachers& row,
                           const School& school = School{}) {
    return Teacher(row.l_name, row.f_name, row.teacher_id, row.email_addr,
                   school  // pass the hydrated school
    );
  }

  // 1. Serialize: Teacher -> JSON
  friend void to_json(nlohmann::json& j, const Teacher& t) {
    j = nlohmann::json{{"lastName", t.m_lName},
                       {"firstName", t.m_fName},
                       {"teacherID", t.m_teacherID},
                       {"email", t.m_emailAddr},
                       {"school", t.m_school}};
  }

  // 2. Deserialize: JSON -> Teacher
  friend void from_json(const nlohmann::json& j, Teacher& t) {
    t.m_lName = j.value("lastName", "");
    t.m_fName = j.value("firstName", "");
    t.m_teacherID = j.value("teacherID", decltype(t.m_teacherID){});
    t.m_emailAddr = j.value("email", "");
    t.m_school = j.value("school", School{});
  }
};  // Teacher

inline std::size_t maxShortNameSize(
    std::span<const Teacher> teachers) noexcept {
  std::size_t maxN{0};
  for (const auto& teacher : teachers) {
    // If fName is present: 1 (initial) + 2 (". ") + lName.size()
    const std::size_t len = teacher.getFName().empty()
                                ? teacher.getLName().size()
                                : teacher.getLName().size() + 3;
    maxN = std::max(maxN, len);
  }
  return maxN;
}
}  // namespace AA

#endif
