// src/TeacherCLI.cpp
#include "TeacherCLI.h"

#include <algorithm>
#include <cctype>
#include <expected>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Hash.h"
#include "OpenTest.h"
#include "ServerClient.h"
#include "Student.h"
#include "Teacher.h"
#include "nlohmann/json.hpp"

namespace {

nlohmann::json makeErrorJson(std::string_view action,
                             std::string_view message) {
  return nlohmann::json{
      {"status", "error"},
      {"data", "teacher"},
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
      return "Login Error";
  }
}

bool is_valid_0_to_10(const std::string& input, int& out_value) {
  // 1. Ensure non-empty and all characters are ASCII digits (rejects "-", ".",
  // spaces, letters)
  if (input.empty() ||
      !std::all_of(input.begin(), input.end(),
                   [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
    return false;
  }

  // 2. Convert safely (handles numbers like "9999999999999999999" without
  // crashing)
  try {
    int val = std::stoi(input);
    if (val >= 0 && val <= 10) {
      out_value = val;
      return true;
    }
  } catch (const std::out_of_range&) {
    return false;
  }

  return false;
}
std::string convertJSONErrorToString(const nlohmann::json& jsonError) {
  std::ostringstream ret;
  ret << "Error: ";
  ret << jsonError.value("message", "Unknown Error");
  return ret.str();
}
void displayRoster(std::ostream& out, const nlohmann::json& rosterJson) {
  auto roster{rosterJson.value("roster", std::vector<AA::Student>{})};
  if (roster.empty()) {
    out << "No students in this class\n";
    return;
  }
  if (!rosterJson["result"].contains("class_period")) {
    std::sort(roster.begin(), roster.end(),
              [](const AA::Student& a, const AA::Student& b) {
                if (a.getClassPeriod() != b.getClassPeriod()) {
                  return a.getClassPeriod() < b.getClassPeriod();
                }
                // Tie-breaker by name
                return a.getName() < b.getName();
              });
  }

  std::size_t nameSize{AA::maxNameSize(roster)};
  for (const auto& student : roster) {
    out << std::setw(4) << student.getClassPeriod();
    out << std::left << std::setw(nameSize) << student.getName() << " | ";
    const auto studentTests{student.getTests()};
    for (const auto& test : studentTests) {
      out << " " << test.getTestName() << " : " << test.getGrade() << " | ";
    }
    out << " GPA: " << student.calculateGPA() << "\n";
  }
}

void handleSelectedTest(std::ostream& out, const AA::Test& test) {
  out << test;
}
void handleSelectedOpenTest(std::ostream& out, const AA::OpenTest& test) {
  out << test;
}
}  // namespace

std::expected<AA::Teacher, nlohmann::json>
AA::Cli::TeacherCli::authenticateTeacher(std::string_view teacherID,
                                         std::string_view password) {
  if (teacherID.empty() || password.empty()) {
    return std::unexpected(makeErrorJson("Log in", "empty username/password"));
  }
  const nlohmann::json credsPayload = {
      {"data", "teacher"},
      {"action", "get_credentials"},
      {"payload", {{"teacher_id", teacherID}}},
  };

  const auto credsResult = m_client.sendRequest(credsPayload);
  if (!credsResult.has_value()) {
    return std::unexpected(makeErrorJson(
        "get_credentials", transportErrorMessage(credsResult.error())));
  }

  const auto& credsJson = *credsResult;
  if (credsJson.value("status", "") != "ok" || !credsJson.contains("result") ||
      !credsJson["result"].is_object()) {
    const std::string msg =
        credsJson.value("message", "Invalid username or password");
    return std::unexpected(makeErrorJson("get_credentials", msg));
  }

  const auto& credsData = credsJson["result"];
  if (!credsData.contains("salt") || !credsData["salt"].is_string() ||
      !credsData.contains("password") || !credsData["password"].is_string()) {
    return std::unexpected(
        makeErrorJson("get_credentials", "Invalid username or password"));
  }

  const std::string expectedHash = Hash::Hash{}(
      std::string{password} + credsData["salt"].get<std::string>());
  if (expectedHash != credsData["password"].get<std::string>()) {
    return std::unexpected(
        makeErrorJson("get_credentials", "Invalid username or password"));
  }

  const nlohmann::json teacherPayload = {
      {"data", "teacher"},
      {"action", "get"},
      {"payload", {{"teacher_id", teacherID}}},
  };

  const auto teacherResult = m_client.sendRequest(teacherPayload);
  if (!teacherResult.has_value()) {
    return std::unexpected(
        makeErrorJson("get", transportErrorMessage(teacherResult.error())));
  }

  const auto& teacherJson = *teacherResult;
  if (teacherJson.value("status", "") != "ok" ||
      !teacherJson.contains("result") || !teacherJson["result"].is_object()) {
    const std::string msg =
        teacherJson.value("message", "Failed to load teacher profile");
    return std::unexpected(makeErrorJson("get", msg));
  }

  const auto& teacherData = teacherJson["result"];
  const auto& target =
      teacherData.contains("teacher") && teacherData["teacher"].is_object()
          ? teacherData["teacher"]
          : teacherData;

  try {
    return std::expected<AA::Teacher, nlohmann::json>(target.get<Teacher>());
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(
        makeErrorJson("get", "Malformed teacher record in response"));
  }
}

std::expected<AA::Teacher, nlohmann::json>
AA::Cli::TeacherCli::handleLoginPrompt() {
  std::string teacherID;
  std::string password;

  m_out << "Teacher ID: ";
  std::getline(m_in >> std::ws, teacherID);
  m_out << "Password: ";
  std::getline(m_in, password);

  return authenticateTeacher(teacherID, password);
}

void AA::Cli::TeacherCli::handlePrintRoster() {
  m_out << "\nPlease type in a class period or 0 for all class periods\n";
  std::string input;
  if (!std::getline(m_in, input)) {
    m_out << "Error processing input\n";
    return;
  }
  int num{-1};
  if (!is_valid_0_to_10(input, num)) {
    m_out << "Invalid: must be an integer from 0 to 10.\n";
  }
  std::string action;
  if (num == 0) {
    action = "get_roster";
  } else {
    action = "get_roster_for_period";
  }
  nlohmann::json payload = {
      {"data", "teacher"},
      {"action", action},
      {"payload",
       {{"teacher_id", m_teacher.getTeacherID()}, {"class_period", num}}}};

  const auto rosterResult = m_client.sendRequest(payload);
  if (!rosterResult.has_value()) {
    m_out << convertJSONErrorToString(makeErrorJson(
        "get_roster", transportErrorMessage(rosterResult.error())));
    return;
  }

  const auto& rosterJson = *rosterResult;
  if (rosterJson.value("status", "") != "ok" ||
      !rosterJson.contains("result") || !rosterJson["result"].is_object()) {
    const std::string msg =
        rosterJson.value("message", "Failed to load roster");
    m_out << convertJSONErrorToString(makeErrorJson("get_roster", msg));
    return;
  }
  displayRoster(m_out, rosterJson);
}

void AA::Cli::TeacherCli::handlePrintTeacherTests() {
  runPaginatedMenu<AA::Test>(
      "Your Tests", "No tests found.", "Select Test",
      // 1. Fetch page
      [this](size_t page, size_t pageSize,
             AA::Client::PaginatedResponse<AA::Test>& out) {
        return m_client.loadTestsForTeacher(m_teacher.getTeacherID(), page,
                                            pageSize, out);
      },
      // 2. Print row
      [this](const AA::Test& test) {
        m_out << test.getTestName() << " [ID: " << test.getTestID() << "]"
              << " - Created on: " << test.getDueDate().toStringWithDay();
      },
      // 3. Handle selection (screen is already cleared right before this runs)
      [this](const AA::Test& selectedTest) {
        handleSelectedTest(m_out, selectedTest);
      });
}

void AA::Cli::TeacherCli::handlePrintTeacherOpenTests() {
  runPaginatedMenu<AA::OpenTest>(
      "Open Tests", "No open tests found.", "Select Open Test",
      // 1. Fetch page
      [this](size_t page, size_t pageSize,
             AA::Client::PaginatedResponse<AA::OpenTest>& out) {
        return m_client.loadOpenTestsForTeacher(m_teacher.getTeacherID(), page,
                                                pageSize, out);
      },
      // 2. Print row
      [this](const AA::OpenTest& openTest) {
        m_out << "Test ID: " << openTest.getTestID()
              << " | Due: " << openTest.getDueDate().toStringWithDay()
              << " | Status: " << openTest.getStatus();
      },
      // 3. Handle selection (screen is already cleared right before this runs)
      [this](const AA::OpenTest& selectedOpenTest) {
        handleSelectedOpenTest(m_out, selectedOpenTest);
      });
}

void AA::Cli::TeacherCli::printMenu() const {
  m_out << "\n=== Teacher CLI ===\n"
        << "1. Log in\n"
        << "2. Roster\n"
        << "3. Your Tests\n"
        << "4. Your Open Tests\n"
        << "5. Exit\n"
        << "Choice: ";
}

void AA::Cli::TeacherCli::run() {
  if (!m_client.isConnected()) {
    m_out << "Failed to connect to server.\n";
    return;
  }

  std::string line;
  while (true) {
    clearScreen();
    printMenu();
    if (!std::getline(m_in >> std::ws, line)) {
      break;
    }
    if (line == "1") {
      if (loggedIn()) {
        m_out << "You are already logged in\n";
        continue;
      }
      clearScreen();
      const auto ret = handleLoginPrompt();
      if (!ret) {
        m_out << ret.error().value("message", "Login failed") << "\n";
        continue;
      }
      m_teacher = *ret;
      m_out << "Log in successful\n";
    } else if (line == "2") {
      if (!loggedIn()) {
        m_out << "\nLog in requires!\n";
        continue;
      }
      clearScreen();
      handlePrintRoster();
      continue;
    } else if (line == "3") {
      if (!loggedIn()) {
        m_out << "\nLog in requires!\n";
        continue;
      }
      clearScreen();
      handlePrintTeacherTests();
      continue;
    } else if (line == "4") {
      if (!loggedIn()) {
        m_out << "\nLog in requires!\n";
        continue;
      }
      clearScreen();
      handlePrintTeacherOpenTests();
      continue;
    } else if (line == "5") {
      m_client.disconnect();
      break;
    } else {
      m_out << "Unknown option.\n";
    }
  }
}
