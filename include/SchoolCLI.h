#ifndef SCHOOL_CLI_H
#define SCHOOL_CLI_H

#include <expected>
#include <iostream>
#include <string_view>
#include <vector>

#include "Gradebook.h"
#include "School.h"
#include "ServerClient.h"
#include "nlohmann/json.hpp"

namespace AA {
namespace Cli {

class SchoolCli {
 private:
  std::expected<AA::School, nlohmann::json> fetchSchoolByID(int schoolID);
  std::expected<std::vector<AA::School>, nlohmann::json> fetchSchools();

  bool schoolSelected() const noexcept { return !m_school.empty(); }
  void handleSelectSchool();
  void handleClearSchool();
  void handleViewSchoolInfo();
  void handleViewGradebook();
  void printMenu() const;

  Client::ServerClient& m_client;
  std::istream& m_in;
  std::ostream& m_out;
  AA::School m_school{};

 public:
  SchoolCli(Client::ServerClient& client, std::istream& in = std::cin,
            std::ostream& out = std::cout);
  SchoolCli(const SchoolCli&) = delete;
  SchoolCli& operator=(const SchoolCli&) = delete;
  SchoolCli(SchoolCli&&) = delete;
  SchoolCli& operator=(SchoolCli&&) = delete;

  void run();
};

}  // namespace Cli
}  // namespace AA

#endif
