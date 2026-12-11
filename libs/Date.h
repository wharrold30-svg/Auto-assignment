// This class handles the date and time

#ifndef DATE_H  // header guard
#define DATE_H

#include <compare>
#include <ctime>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace nlohmann {
template <>
struct adl_serializer<std::tm> {
  static void to_json(json& j, const std::tm& time) {
    j["month"] = time.tm_mon;
    j["day"] = time.tm_mday;
    j["year"] = time.tm_year;
    j["hour"] = time.tm_hour;
    j["min"] = time.tm_min;
    j["sec"] = time.tm_sec;
    j["isdst"] = time.tm_isdst;
  }

  static void from_json(const json& j, std::tm& time) {
    time.tm_mon = j["month"].get<int>();
    time.tm_mday = j["day"].get<int>();
    time.tm_year = j["year"].get<int>();
    time.tm_hour = j["hour"].get<int>();
    time.tm_min = j["min"].get<int>();
    time.tm_sec = j["sec"].get<int>();
    time.tm_isdst = j["isdst"].get<int>();
    std::mktime(&time);
  }
};  // adl_serializer
}  // namespace nlohmann

namespace DT {
class Date {
 private:
  mutable std::tm m_date{};
  bool m_isLT{false};
  bool validateDateTime(std::string_view str) const;

 public:
  Date();
  explicit Date(const std::tm& date);
  // Valid date/time string formats accepted by DT::Date::validateDateTime():
  //   1. RFC 5322 with weekday    : "Day, DD Mon YYYY HH:MM:SS +HHMM"   (e.g.,
  //   "Wed, 18 Nov 2026 14:30:00 +0000")
  //   2. RFC 5322 without weekday : "DD Mon YYYY HH:MM:SS +HHMM"        (e.g.,
  //   "18 Nov 2026 14:30:00 +0000")
  //   3. SQL / Log format         : "YYYY-MM-DD HH:MM:SS[.ffffff]"    (e.g.,
  //   "2026-11-18 14:30:00")
  //   4. ISO 8601 / RFC 3339      : "YYYY-MM-DDTHH:MM:SS[.ffffff]Z"   (e.g.,
  //   "2026-11-18T14:30:00Z" or with "+HHMM"/"-HHMM")
  // Note: A date-only string without a time component (such as "2026-11-18") is
  // not currently accepted.

  explicit Date(std::string_view date);

  Date(const Date& otherDate);
  Date& operator=(const Date& rhs);
  Date(Date&& otherDate) = default;
  Date& operator=(Date&& rhs) = default;

  ~Date() = default;

  // Member swap() used to implement ninmember swap()
  void swap(Date& otherDate) noexcept;
  friend void swap(Date& one, Date& other) noexcept;

  // getters
  inline const std::tm& getTM() const { return m_date; }
  // ============================================================================
  // 1. RFC 5322 with Weekday (Email Header Standard)
  // Example: "Wed, 18 Nov 2026 14:30:00 +0000"
  // ============================================================================
  std::string toStringWithDay() const;
  // ============================================================================
  // 2. RFC 5322 without Weekday
  // Example: "18 Nov 2026 14:30:00 +0000"
  // ============================================================================
  std::string toStringNoDay() const;
  // ============================================================================
  // 3. SQL / Log Format (Database Standard)
  // Example: "2026-11-18 14:30:00"
  // ============================================================================
  std::string toStringSql() const;
  // ============================================================================
  // 4. ISO 8601 / RFC 3339 Format (API & JSON Standard)
  // Example: "2026-11-18T14:30:00Z" (or using timezone offset)
  // ============================================================================
  std::string toStringJSON() const;

  inline std::string getStr() const { return toStringNoDay(); }

  inline std::chrono::system_clock::time_point toTimePoint() const {
    std::tm copy = m_date;
    std::time_t time_t_val = m_isLT ? std::mktime(&copy) : timegm(&copy);
    return std::chrono::system_clock::from_time_t(time_t_val);
  }

  explicit operator std::string() const;
  bool empty() const;
  inline bool isLT() const { return m_isLT; }

  // setters
  // Valid date/time string formats accepted by DT::Date::validateDateTime():
  //   1. RFC 5322 with weekday    : "Day, DD Mon YYYY HH:MM:SS +HHMM"   (e.g.,
  //   "Wed, 18 Nov 2026 14:30:00 +0000")
  //   2. RFC 5322 without weekday : "DD Mon YYYY HH:MM:SS +HHMM"        (e.g.,
  //   "18 Nov 2026 14:30:00 +0000")
  //   3. SQL / Log format         : "YYYY-MM-DD HH:MM:SS[.ffffff]"    (e.g.,
  //   "2026-11-18 14:30:00")
  //   4. ISO 8601 / RFC 3339      : "YYYY-MM-DDTHH:MM:SS[.ffffff]Z"   (e.g.,
  //   "2026-11-18T14:30:00Z" or with "+HHMM"/"-HHMM")
  // Note: A date-only string without a time component (such as "2026-11-18") is
  // not currently accepted.

  void setTM(std::string_view str = " ");
  void setTM(const std::tm& date) { m_date = date; }
  inline void normalize() { std::mktime(&m_date); }
  void clear();
  // a pair of functions for converting m_date to either GMT or local time
  void convertToGmt();
  void convertToLT();

  // subtraction operator returss a double that isbthe
  // difference between the two different Date objectsin seconds.
  // iff the rhs is older than the lhs then a negative is returned
  double operator-(const Date& otherDate) const {
    std::tm rhs = otherDate.getTM();
    std::tm lhs = getTM();
    return std::difftime(std::mktime(&rhs), std::mktime(&lhs));
  }
  // spaceship operator and equal-to operator
  // newer dates are less than older dates; therefore,
  //(lhs < rhs) will be true if lhs is newer than rhs
  std::strong_ordering operator<=>(const Date& rhs) const {
    return rhs.toTimePoint() <=> toTimePoint();
  }

  bool operator==(const Date& rhs) const {
    return toTimePoint() == rhs.toTimePoint();
  }

  // 1. Serialize: Date -> JSON
  friend void to_json(nlohmann::json& j, const Date& d) {
    j = nlohmann::json{{"date", d.m_date}, {"isLT", d.m_isLT}};
  }

  // 2. Deserialize: JSON -> Date
  friend void from_json(const nlohmann::json& j, Date& d) {
    d.m_date = j.value("date", std::tm{});
    d.m_isLT = j.value("isLT", false);
  }

};  // Date

void swap(Date& one, Date& other) noexcept;

class DateError : public std::runtime_error {
 public:
  explicit DateError(std::string_view msg)
      : std::runtime_error(std::format("Date error: {}", msg)) {}
};  // DateError

Date getCurrentTimeGMT();
Date getCurrentTimeLT();
}  // namespace DT

std::ostream& operator<<(std::ostream& os, const DT::Date& date);

std::time_t getCurrentTime();
#endif  // header guard
