#ifndef GRADEBOOK_H
#define GRADEBOOK_H
#include <compare>
#include <string>

#include "nlohmann/json.hpp"
#include "sql/SSQLS.h"

namespace AA {
class Gradebook {
 private:
  std::string m_name;
  std::string m_url;
  // this is the template for the post string that must be sent to the grade
  // book to manipulate the grades
  std::string m_postTemp;

 public:
  Gradebook() = default;
  Gradebook(const Gradebook& other)
      : m_name{other.m_name},
        m_url{other.m_url},
        m_postTemp{other.m_postTemp} {}
  Gradebook& operator=(const Gradebook& other) {
    if (this != &other) {
      m_name = other.m_name;
      m_url = other.m_url;
      m_postTemp = other.m_postTemp;
    }
    return *this;
  }

  Gradebook(Gradebook&& other) noexcept
      : m_name{std::move(other.m_name)},
        m_url{std::move(other.m_url)},
        m_postTemp{std::move(other.m_postTemp)} {}

  Gradebook& operator=(Gradebook&& other) noexcept {
    if (this != &other) {  // Guard against self-assignment
      m_name = std::move(other.m_name);
      m_url = std::move(other.m_url);
      m_postTemp = std::move(other.m_postTemp);
    }
    return *this;
  }
  // getters
  const std::string& getName() const { return m_name; }
  const std::string& getURL() const { return m_url; }
  const std::string& getPostTemp() const { return m_postTemp; }

  // setters
  void setName(std::string_view str) { m_name = str; }
  void setURL(std::string_view str) { m_url = str; }
  void setPostTemp(std::string_view str) { m_postTemp = str; }

  // clear
  void clear() { *this = Gradebook{}; }

  // empty
  bool empty() const noexcept {
    return m_name.empty() && m_url.empty() && m_postTemp.empty();
  }

  std::strong_ordering operator<=>(const Gradebook& rhs) const {
    return m_name <=> rhs.m_name;
  }
  bool operator==(const Gradebook& rhs) const { return m_name == rhs.m_name; }

  // Converts domain Gradebook -> SSQLS struct (for database writes)
  SSQLS::gradebooks toSSQLS() const {
    SSQLS::gradebooks row;
    row.name = m_name;
    row.url = m_url;
    row.post_temp_script =
        m_postTemp;  // Or matching field name in your SSQLS definition
    return row;
  }

  static Gradebook fromSSQLS(const SSQLS::gradebooks& row) {
    Gradebook gb;
    gb.setName(row.name);
    gb.setURL(row.url);
    gb.setPostTemp(row.post_temp_script);
    return gb;
  }

  // 1. Serialize: Gradebook -> JSON
  friend void to_json(nlohmann::json& j, const Gradebook& g) {
    j = nlohmann::json{
        {"name", g.m_name}, {"url", g.m_url}, {"postTemplate", g.m_postTemp}};
  }

  // 2. Deserialize: JSON -> Gradebook
  friend void from_json(const nlohmann::json& j, Gradebook& g) {
    g.m_name = j.value("name", "");
    g.m_url = j.value("url", "");
    g.m_postTemp = j.value("postTemplate", "");
  }
};
}  // namespace AA
#endif
