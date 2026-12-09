#ifndef TEACHER_CLI_H
#define TEACHER_CLI_H

#include <expected>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

#include "ServerClient.h"
#include "Student.h"
#include "Teacher.h"
#include "Test.h"
#include "nlohmann/json.hpp"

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
  void promptAssignStudentsAfterOpen(int openTestId);
  void openExistingTestForClass(const AA::Test& sourceTest);
  void handlePrintTeacherOpenTests();
  void handlePrintGradebook();
  void handleCreateTest();
  std::optional<std::vector<AA::Student>> promptAndFetchRoster();

  void assignStudentsToOpenTest(int openTestId, bool allowMultiple);

  void handleInsertSingleStudentIntoOpenTest();
  void handleInsertMultipleStudentsIntoOpenTest();
  void handlePrintReport();
  void handleLogout();
  void closeSelectedTest(const AA::OpenTest& openTest);
  void deleteSelectedTest(const AA::Test& test);
  void editSelectedTest(AA::Test test);

  void handleUpdateGradebook();

  Client::ServerClient& m_client;
  std::istream& m_in;
  std::ostream& m_out;
  Teacher m_teacher{};

 public:
  TeacherCli(Client::ServerClient& client, std::istream& in = std::cin,
             std::ostream& out = std::cout);
  TeacherCli(const TeacherCli&) = delete;
  TeacherCli& operator=(const TeacherCli&) = delete;
  TeacherCli(TeacherCli&&) = delete;
  TeacherCli& operator=(TeacherCli&&) = delete;

  void run();
};
}  // namespace Cli
}  // namespace AA
#endif
