#include "SchoolCLI.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <expected>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "Gradebook.h"
#include "School.h"
#include "ServerClient.h"
#include "nlohmann/json.hpp"

namespace {

nlohmann::json makeErrorJson(std::string_view action,
                             std::string_view message) {
  return nlohmann::json{
      {"status", "error"},
      {"data", "school"},
      {"action", action},
      {"message", message},
  };
}

std::string_view transportErrorMessage(
    AA::Client::TransportError err) noexcept {
  using AA::Client::TransportError;
  switch (err) {
    case TransportError::NotConnected:
    case TransportError::ConnectFailed:
      return "Connection failed";
    case TransportError::SendFailed:
      return "Send failed";
    case TransportError::ReceiveFailed:
      return "Receive failed";
    case TransportError::InvalidJson:
      return "Invalid server response";
    default:
      return "Request Error";
  }
}

void clearScreen(std::ostream& out) { out << "\033[2J\033[1;1H" << std::flush; }

std::string_view trim(std::string_view sv) noexcept {
  const auto first = sv.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = sv.find_last_not_of(" \t\r\n");
  return sv.substr(first, last - first + 1);
}

}  // namespace

AA::Cli::SchoolCli::SchoolCli(Client::ServerClient& client, std::istream& in,
                              std::ostream& out)
    : m_client(client), m_in(in), m_out(out) {}

std::expected<AA::School, nlohmann::json> AA::Cli::SchoolCli::fetchSchoolByID(
    int schoolID) {
  if (schoolID <= 0) {
    return std::unexpected(makeErrorJson("get", "Invalid school ID"));
  }

  const nlohmann::json payload = {
      {"data", "school"},
      {"action", "get"},
      {"payload", {{"school_id", schoolID}}},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(
        makeErrorJson("get", transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].is_object()) {
    return std::unexpected(
        makeErrorJson("get", json.value("message", "Failed to load school")));
  }

  const auto& resultObj = json["result"];
  const auto& target =
      resultObj.contains("school") && resultObj["school"].is_object()
          ? resultObj["school"]
          : resultObj;

  try {
    return std::expected<AA::School, nlohmann::json>(target.get<AA::School>());
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(
        makeErrorJson("get", "Malformed school record in response"));
  }
}

std::expected<std::vector<AA::School>, nlohmann::json>
AA::Cli::SchoolCli::fetchSchools() {
  const nlohmann::json payload = {
      {"data", "school"},
      {"action", "list"},
      {"payload", nlohmann::json::object()},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(
        makeErrorJson("list", transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].contains("schools") ||
      !json["result"]["schools"].is_array()) {
    return std::unexpected(
        makeErrorJson("list", json.value("message", "Failed to load schools")));
  }

  try {
    auto schools = json["result"]["schools"].get<std::vector<AA::School>>();
    std::ranges::sort(schools);
    return schools;
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(
        makeErrorJson("list", "Malformed school list from server"));
  }
}

void AA::Cli::SchoolCli::handleSelectSchool() {
  const auto listRes = fetchSchools();
  if (!listRes) {
    m_out << listRes.error().value("message", "Error loading schools") << "\n";
    return;
  }

  const auto& schools = *listRes;
  if (schools.empty()) {
    m_out << "No schools found.\n";
    return;
  }

  m_out << "=== Available Schools ===\n\n";
  for (std::size_t i = 0; i < schools.size(); ++i) {
    m_out << std::format("[{}] {} [ID: {}] — {}\n", i + 1, schools[i].getName(),
                         schools[i].getSchoolID(), schools[i].getAddress());
  }

  m_out << "\nEnter school number (or 0 to cancel): " << std::flush;
  std::string line;
  if (!std::getline(m_in, line)) {
    return;
  }

  const auto cleaned = trim(line);
  std::size_t choice = 0;
  const auto [ptr, ec] =
      std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), choice);
  if (ec != std::errc{} || ptr != cleaned.data() + cleaned.size() ||
      choice > schools.size()) {
    m_out << "Invalid selection.\n";
    return;
  }
  if (choice == 0) {
    return;
  }

  const auto& picked = schools[choice - 1];
  const auto schoolRes = fetchSchoolByID(picked.getSchoolID());
  if (!schoolRes) {
    m_out << schoolRes.error().value("message", "Failed to load school")
          << "\n";
    return;
  }

  m_school = *schoolRes;
  m_out << std::format("Selected '{}' (ID: {}).\n", m_school.getName(),
                       m_school.getSchoolID());
}

void AA::Cli::SchoolCli::handleClearSchool() {
  m_out << std::format("\nClearing active school '{}' (ID: {})...\n",
                       m_school.getName(), m_school.getSchoolID());
  m_school.clear();
  clearScreen(m_out);
  m_out << "Active school cleared.\n";
}

void AA::Cli::SchoolCli::handleViewSchoolInfo() {
  m_out << "=== School Details ===\n\n"
        << std::format("School ID: {}\n", m_school.getSchoolID())
        << std::format("Name:      {}\n",
                       m_school.getName().empty() ? "N/A" : m_school.getName())
        << std::format("Address:   {}\n", m_school.getAddress().empty()
                                              ? "N/A"
                                              : m_school.getAddress())
        << std::format("Gradebook: {}\n",
                       m_school.getGradebook().getName().empty()
                           ? "None"
                           : m_school.getGradebook().getName());
}

void AA::Cli::SchoolCli::handleViewGradebook() {
  const auto& gb = m_school.getGradebook();
  if (gb.empty()) {
    m_out << "No gradebook attached to this school.\n";
    return;
  }

  m_out << std::format("=== Gradebook: {} ===\n", gb.getName());
}

void AA::Cli::SchoolCli::printMenu() const {
  m_out << "\n=== School CLI ===\n"
        << "1. Select School\n"
        << "2. View School Info\n"
        << "3. View Gradebook\n"
        << "4. Clear Active School\n"
        << "5. Exit\n"
        << "Choice: " << std::flush;
}

void AA::Cli::SchoolCli::run() {
  if (!m_client.isConnected()) {
    m_out << "Failed to connect to server.\n";
    return;
  }

  auto ensureSelected = [this]() -> bool {
    if (!schoolSelected()) {
      m_out << "\nSelect a school first!\n";
      return false;
    }
    return true;
  };

  auto pauseForEnter = [this]() {
    m_out << "\nPress Enter to continue..." << std::flush;
    std::string dummy;
    std::getline(m_in, dummy);
  };

  std::string line;
  while (true) {
    clearScreen(m_out);
    printMenu();
    if (!std::getline(m_in, line)) {
      break;
    }

    const auto choice = trim(line);

    if (choice == "1") {
      clearScreen(m_out);
      handleSelectSchool();
      pauseForEnter();
    } else if (choice == "2") {
      if (!ensureSelected()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleViewSchoolInfo();
      pauseForEnter();
    } else if (choice == "3") {
      if (!ensureSelected()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleViewGradebook();
      pauseForEnter();
    } else if (choice == "4") {
      if (!ensureSelected()) {
        pauseForEnter();
        continue;
      }
      handleClearSchool();
      pauseForEnter();
    } else if (choice == "5") {
      break;
    } else {
      m_out << "Unknown option.\n";
      pauseForEnter();
    }
  }

  m_client.disconnect();
}
