#ifndef SCHOOL_H
#define SCHOOL_H

#include <compare>
#include <string>
#include <string_view>

#include "Gradebook.h"
#include "nlohmann/json.hpp"
#include "sql/SSQLS.h"

namespace AA {
class School {
 private:
  int m_schoolID{0};
  std::string m_name;
  std::string m_address;
  Gradebook m_gradebook;

 public:
  School() = default;
  School(int schoolID, std::string_view name, std::string_view address,
         const Gradebook& gradebook = {})
      : m_schoolID{schoolID},
        m_name{name},
        m_address{address},
        m_gradebook{gradebook} {}
  School(std::string_view name, std::string_view address,
         const Gradebook& gradebook)
      : m_name{name}, m_address{address}, m_gradebook{gradebook} {}

  // getters
  int getSchoolID() const noexcept { return m_schoolID; }
  const std::string& getName() const noexcept { return m_name; }
  const std::string& getAddress() const noexcept { return m_address; }
  const Gradebook& getGradebook() const noexcept { return m_gradebook; }

  // setters
  void setSchoolID(int schoolID) noexcept { m_schoolID = schoolID; }
  void setName(std::string_view name) { m_name = name; }
  void setAddress(std::string_view address) { m_address = address; }
  void setGradebook(const Gradebook& gradebook) { m_gradebook = gradebook; }

  // clear & empty
  void clear() { *this = School{}; }

  bool empty() const noexcept {
    return (m_schoolID <= 0) && m_name.empty() && m_address.empty() &&
           m_gradebook.empty();
  }

  std::strong_ordering operator<=>(const School& rhs) const {
    if (auto ret{m_name <=> rhs.m_name}; ret != 0) {
      return ret;
    }
    return m_address <=> rhs.m_address;
  }
  bool operator==(const School& rhs) const {
    return (m_name == rhs.m_name) && (m_address == rhs.m_address);
  }

  SSQLS::schools toSSQLS() const {
    SSQLS::schools row;
    row.school_id = m_schoolID;
    row.name = m_name;
    row.address = m_address;
    row.gradebook = m_gradebook.getName();
    return row;
  }

  void fromSSQLS(const mysqlpp::Row& row) {
    SSQLS::schools ssqlsRow(row);
    m_schoolID = ssqlsRow.school_id;
    m_name = ssqlsRow.name;
    m_address = ssqlsRow.address;

    Gradebook gb{};
    gb.setName(std::string{ssqlsRow.gradebook});
    m_gradebook = std::move(gb);
  }

  // Static overload used by gradebook.cpp (and any SSQLS + Gradebook callers)
  static School fromSSQLS(const SSQLS::schools& row, const Gradebook& gb) {
    return School(static_cast<int>(row.school_id), std::string(row.name),
                  std::string(row.address), gb);
  }

  // 1. Serialize: School -> JSON
  friend void to_json(nlohmann::json& j, const School& s) {
    j = nlohmann::json{{"school_id", s.m_schoolID},
                       {"name", s.m_name},
                       {"address", s.m_address},
                       {"gradebook", s.m_gradebook}};
  }

  // 2. Deserialize: JSON -> School
  friend void from_json(const nlohmann::json& j, School& s) {
    s.m_schoolID = j.value("school_id", 0);
    s.m_name = j.value("name", "");
    s.m_address = j.value("address", "");
    s.m_gradebook = j.value("gradebook", Gradebook{});
  }
};  // School
}  // namespace AA

#endif
