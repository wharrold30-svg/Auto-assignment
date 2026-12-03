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
  std::string m_name;
  std::string m_address;
  Gradebook m_gradebook;
  // evenrually i'll have to have some for howbto parce the data taat im sending
  // to the gradebook or create my own gradebook

 public:
  School() = default;
  School(std::string_view name, std::string_view address,
         const Gradebook& gradebook)
      : m_name{name}, m_address{address}, m_gradebook{gradebook} {}

  // getters
  const std::string& getName() const { return m_name; }
  const std::string& getAddress() const { return m_address; }
  const Gradebook& getGradebook() const { return m_gradebook; }

  // setter
  void setName(std::string_view name) { m_name = name; }
  void setAddress(std::string_view address) { m_address = address; }
  void setGradebook(const Gradebook& gradebook) { m_gradebook = gradebook; }

  // clear
  void clear() { *this = School{}; }

  // empty
  bool empty() const noexcept {
    return m_name.empty() && m_address.empty() && m_gradebook.empty();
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
    row.name = m_name;
    row.address = m_address;
    row.gradebook = m_gradebook.getName();
    return row;
  }

  static School fromSSQLS(const SSQLS::schools& row,
                          const Gradebook& gradebook) {
    return School(row.name, row.address, gradebook);
  }

  // 1. Serialize: School -> JSON
  friend void to_json(nlohmann::json& j, const School& s) {
    j = nlohmann::json{{"name", s.m_name},
                       {"address", s.m_address},
                       {"gradebook", s.m_gradebook}};
  }

  // 2. Deserialize: JSON -> School
  friend void from_json(const nlohmann::json& j, School& s) {
    s.m_name = j.value("name", "");
    s.m_address = j.value("address", "");
    s.m_gradebook = j.value("gradebook", Gradebook{});
  }
};  // School
}  // namespace AA

#endif
