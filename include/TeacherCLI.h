#ifndef TEACHER_CLI_H
#define TEACHER_CLI_H

#include <expected>
#include <iostream>
#include <string_view>

#include "ServerClient.h"
#include "Teacher.h"
#include "Test.h"

namespace AA {
namespace Cli {
class TeacherCli {
 private:
  void clearScreen() {
    // \033[2J clears the visible screen
    // \033[1;1H moves the cursor to row 1, column 1
    m_out << "\033[2J\033[1;1H" << std::flush;
  }
  template <typename T, typename FetchFn, typename PrintFn, typename SelectFn>
  void runPaginatedMenu(const std::string& title,
                        const std::string& emptyMessage,
                        const std::string& selectLabel, FetchFn fetchPage,
                        PrintFn printItem, SelectFn onSelect) {
    size_t currentPage = 1;
    const size_t pageSize = 5;

    while (true) {
      AA::Client::PaginatedResponse<T> pageData;

      // 1. Fetch current page from server
      if (!fetchPage(currentPage, pageSize, pageData)) {
        m_out << "\n[Error] Failed to load " << title << " from server.\n";
        return;
      }

      if (pageData.totalItems == 0) {
        m_out << "\n" << emptyMessage << "\n";
        return;
      }

      // Clamp page if items were deleted on the server while browsing
      if (currentPage > pageData.totalPages) {
        currentPage = pageData.totalPages;
        continue;
      }

      // 2. Render current page
      m_out << "\n========================================\n";
      m_out << " " << title << " (Page " << pageData.page << " of "
            << pageData.totalPages << " | Total: " << pageData.totalItems
            << ")\n";
      m_out << "========================================\n";

      for (size_t i = 0; i < pageData.tests.size(); ++i) {
        m_out << (i + 1) << ". ";
        printItem(pageData.tests[i]);
        m_out << "\n";
      }

      // 3. Render navigation controls
      m_out << "\nOptions: ";
      if (currentPage > 1) m_out << "[P]revious  ";
      if (currentPage < pageData.totalPages) m_out << "[N]ext  ";
      if (pageData.totalPages > 1) m_out << "[S]elect Page  ";
      m_out << "[1-" << pageData.tests.size() << "] " << selectLabel
            << "  [Q]uit\n> ";

      std::string input;
      if (!std::getline(m_in, input)) {
        break;  // Exit cleanly on EOF
      }
      if (input.empty()) continue;

      char cmd =
          static_cast<char>(std::tolower(static_cast<unsigned char>(input[0])));

      if (cmd == 'n') {
        if (currentPage < pageData.totalPages) {
          ++currentPage;
          // Only clear the screen if page actually changes
          clearScreen();
        } else {
          m_out << "Already on the last page.\n";
        }
      } else if (cmd == 'p') {
        if (currentPage > 1) {
          --currentPage;
          // Only clear the screen if page actually changes
          clearScreen();
        } else {
          m_out << "Already on the first page.\n";
        }
      } else if (cmd == 's') {
        if (pageData.totalPages <= 1) {
          m_out << "Only 1 page is available.\n";
          continue;
        }

        m_out << "Enter page number (1-" << pageData.totalPages << "): ";
        std::string pageInput;
        if (!std::getline(m_in, pageInput)) {
          break;
        }

        try {
          size_t targetPage = std::stoul(pageInput);
          if (targetPage >= 1 && targetPage <= pageData.totalPages) {
            if (targetPage != currentPage) {
              currentPage = targetPage;
              clearScreen();
            }

          } else {
            m_out << "Page must be between 1 and " << pageData.totalPages
                  << ".\n";
          }
        } catch (const std::exception&) {
          m_out << "Invalid page number.\n";
        }
      } else if (cmd == 'q') {
        break;
      } else {
        try {
          size_t selection = std::stoul(input);
          if (selection >= 1 && selection <= pageData.tests.size()) {
            const T& selectedItem = pageData.tests[selection - 1];
            // Only clear the screen if a valid item number was selected
            clearScreen();
            onSelect(selectedItem);
          } else {
            m_out << "Please enter a number between 1 and "
                  << pageData.tests.size() << ".\n";
          }
        } catch (const std::exception&) {
          m_out << "Unrecognized command.\n";
        }
      }
    }
  }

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
