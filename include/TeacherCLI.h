#ifndef TEACHER_CLI_H
#define TEACHER_CLI_H

#include <expected>
#include <iostream>
#include <string_view>

#include "ServerClient.h"
#include "Teacher.h"

namespace AA {
namespace Cli {
class TeacherCli {
 private:
  // Throws on unexpected system/DB errors; returns LoginError on normal auth
  // rejection
  std::expected<Teacher, nlohmann::json> authenticateTeacher(
      std::string_view teacherID, std::string_view password);
  std::expected<Teacher, nlohmann::json> handleLoginPrompt();
  bool loggedIn() const noexcept { return !m_teacher.empty(); }
  void printMenu() const;
  void handlePrintRoster();
  void handlePrintTeacherTests();
  void handlePrintOtherTests();
  void handlePrintTeacherOpenTests();
  void handlePrintGradebook();
  void handleCreateTest();
  void handlePrintReport();

  Client::ServerClient& m_client;
  std::istream& m_in;
  std::ostream& m_out;
  Teacher m_teacher{};

 public:
  TeacherCli(Client::ServerClient& client, std::istream& in = std::cin,
             std::ostream& out = std::cout);

  void run();
};
}  // namespace Cli
}  // namespace AA
#endif
