#ifndef STUDENT_CLI_H
#define STUDENT_CLI_H

#include <expected>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

#include "GradeRecord.h"
#include "ServerClient.h"
#include "Student.h"
#include "Test.h"
#include "nlohmann/json.hpp"

namespace AA {
namespace Cli {
class StudentCli {
 private:
  // Inside private: of AA::Cli::StudentCli
  struct ScheduleEntry {
    unsigned int classPeriod{0};
    std::string subject;
    std::string teacherID;
    std::string teacherName;
  };

  // Throws on unexpected system/DB errors; returns LoginError on normal auth
  // rejection
  std::expected<Student, nlohmann::json> authenticateStudent(
      std::string_view studentID, std::string_view password);
  std::expected<Student, nlohmann::json> handleLoginPrompt();
  bool loggedIn() const noexcept { return !m_student.empty(); }
  void handleLogout();
  std::expected<std::vector<AA::OpenTest>, nlohmann::json>
  fetchStudentOpenTests();
  std::expected<AA::Test, nlohmann::json> fetchTestByID(
      std::string_view testID);
  std::expected<std::vector<ScheduleEntry>, nlohmann::json>
  fetchStudentSchedule();
  void handleViewSchedule();
  void handleTakeOpenTest();

  std::expected<std::vector<AA::GradeRecord>, nlohmann::json>
  fetchStudentGrades();
  void handleViewGrades();

  void viewStudentReport();
  void printMenu() const;

  Client::ServerClient& m_client;
  std::istream& m_in;
  std::ostream& m_out;
  Student m_student{};

 public:
  StudentCli(Client::ServerClient& client, std::istream& in = std::cin,
             std::ostream& out = std::cout);
  StudentCli(const StudentCli&) = delete;
  StudentCli& operator=(const StudentCli&) = delete;
  StudentCli(StudentCli&&) = delete;
  StudentCli& operator=(StudentCli&&) = delete;

  void run();
};
}  // namespace Cli
}  // namespace AA
#endif
