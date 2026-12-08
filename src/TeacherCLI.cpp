// src/TeacherCLI.cpp
#include "TeacherCLI.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <expected>
#include <format>
#include <iostream>
#include <numeric>
#include <optional>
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

void displayRoster(std::ostream& out, std::span<const AA::Student> roster) {
  if (roster.empty()) {
    std::println(out, "No students in this class");
    return;
  }

  const std::size_t nameSize{AA::maxNameSize(roster)};
  auto outIt = std::ostreambuf_iterator<char>(out);

  std::size_t num{1};
  for (const auto& student : roster) {
    std::format_to(outIt, "{:>5}){:>4}{:<{}} | ", num, student.getClassPeriod(),
                   std::format("{} {}", student.getLName(), student.getFName()),
                   nameSize);
    ++num;

    for (const auto& test : student.getTests()) {
      std::format_to(outIt, " {} : {} | ", test.getTestName(), test.getGrade());
    }

    std::format_to(outIt, " GPA: {:.2f}\n", student.calculateGPA());
  }
}

void handleSelectedTest(std::ostream& out, const AA::Test& test) {
  out << test;
}

void handleSelectedOpenTest(std::ostream& out, const AA::OpenTest& test) {
  out << test;
}

std::optional<std::size_t> parseSelectionIndex(std::string_view input,
                                               std::size_t maxItems) noexcept {
  // Trim leading/trailing whitespace
  const auto first = input.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return std::nullopt;
  }
  const auto last = input.find_last_not_of(" \t\r\n");
  input = input.substr(first, last - first + 1);

  std::size_t idx{0};
  const auto [ptr, ec] =
      std::from_chars(input.data(), input.data() + input.size(), idx);

  // Ensure the entire trimmed string was parsed as digits and is within [1,
  // maxItems]
  if (ec != std::errc{} || ptr != input.data() + input.size() || idx < 1 ||
      idx > maxItems) {
    return std::nullopt;
  }

  return idx - 1;  // Convert 1-based display number to 0-based vector index
}

std::optional<std::vector<std::size_t>> parseMultiSelectionIndices(
    std::string_view input, std::size_t maxItems) {
  // Trim leading/trailing whitespace
  const auto first = input.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return std::nullopt;
  }
  const auto last = input.find_last_not_of(" \t\r\n");
  input = input.substr(first, last - first + 1);

  if (input == "all" || input == "ALL") {
    std::vector<std::size_t> allIndices(maxItems);
    std::iota(allIndices.begin(), allIndices.end(), 0);
    return allIndices;
  }

  std::vector<std::size_t> indices;
  std::stringstream ss{std::string{input}};
  std::string token;

  while (std::getline(ss, token, ',')) {
    // Trim whitespace around token
    const auto tStart = token.find_first_not_of(" \t");
    if (tStart == std::string::npos) continue;
    const auto tEnd = token.find_last_not_of(" \t");
    token = token.substr(tStart, tEnd - tStart + 1);

    // Check for range syntax e.g. "2-5"
    if (const auto dashPos = token.find('-'); dashPos != std::string::npos) {
      const auto startIdx =
          parseSelectionIndex(token.substr(0, dashPos), maxItems);
      const auto endIdx =
          parseSelectionIndex(token.substr(dashPos + 1), maxItems);
      if (!startIdx || !endIdx || *startIdx > *endIdx) {
        return std::nullopt;
      }
      for (std::size_t i = *startIdx; i <= *endIdx; ++i) {
        indices.push_back(i);
      }
    } else {
      const auto idx = parseSelectionIndex(token, maxItems);
      if (!idx) {
        return std::nullopt;
      }
      indices.push_back(*idx);
    }
  }

  if (indices.empty()) {
    return std::nullopt;
  }

  // Sort and deduplicate so the same student isn't added twice
  std::ranges::sort(indices);
  const auto [dupBegin, dupEnd] = std::ranges::unique(indices);
  indices.erase(dupBegin, dupEnd);

  return indices;
}
// Inside anonymous namespace in src/TeacherCLI.cpp
constexpr std::array<std::string_view, 12> kAllowedSubjects = {
    "Mathematics",      "English / Language Arts",
    "Science",          "Biology",
    "Chemistry",        "Physics",
    "History",          "Social Studies",
    "Foreign Language", "Computer Science",
    "Economics",        "Psychology",
};

std::optional<std::string_view> promptForSubject(std::ostream& out,
                                                 std::istream& in,
                                                 bool allowAll = false) {
  out << "\nSelect a Subject:\n";
  if (allowAll) {
    out << "  0. All Subjects\n";
  }
  for (std::size_t i = 0; i < kAllowedSubjects.size(); ++i) {
    std::println(out, " {:>2}. {}", i + 1, kAllowedSubjects[i]);
  }
  out << "Choice: ";

  std::string input;
  if (!std::getline(in >> std::ws, input)) {
    return std::nullopt;
  }

  if (allowAll && input == "0") {
    return std::string_view{""};  // Empty string means no subject filter
  }

  const auto idx = parseSelectionIndex(input, kAllowedSubjects.size());
  if (!idx) {
    out << "Invalid subject selection.\n";
    return std::nullopt;
  }

  return kAllowedSubjects[*idx];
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

std::optional<std::vector<AA::Student>>
AA::Cli::TeacherCli::promptAndFetchRoster() {
  m_out << "\nPlease type in a class period or 0 for all class periods: ";
  std::string input;
  if (!std::getline(m_in, input)) {
    m_out << "Error processing input\n";
    return std::nullopt;
  }

  int num{-1};
  if (!is_valid_0_to_10(input, num)) {
    m_out << "Invalid: must be an integer from 0 to 10.\n";
    return std::nullopt;
  }

  const std::string action =
      (num == 0) ? "get_roster" : "get_roster_for_period";

  const nlohmann::json payload = {
      {"data", "teacher"},
      {"action", action},
      {"payload",
       {{"teacher_id", m_teacher.getTeacherID()}, {"class_period", num}}}};

  const auto rosterResult = m_client.sendRequest(payload);
  if (!rosterResult.has_value()) {
    m_out << convertJSONErrorToString(makeErrorJson(
                 action, transportErrorMessage(rosterResult.error())))
          << '\n';
    return std::nullopt;
  }

  const auto& rosterJson = *rosterResult;
  if (rosterJson.value("status", "") != "ok" ||
      !rosterJson.contains("result") || !rosterJson["result"].is_object()) {
    const std::string msg =
        rosterJson.value("message", "Failed to load roster");
    m_out << convertJSONErrorToString(makeErrorJson(action, msg)) << '\n';
    return std::nullopt;
  }

  // Support "roster" either inside "result" or at the root JSON object
  const auto& resultObj = rosterJson["result"];
  const nlohmann::json* rosterArray = nullptr;
  if (resultObj.contains("roster") && resultObj["roster"].is_array()) {
    rosterArray = &resultObj["roster"];
  } else if (rosterJson.contains("roster") && rosterJson["roster"].is_array()) {
    rosterArray = &rosterJson["roster"];
  }

  if (rosterArray == nullptr || rosterArray->empty()) {
    return std::vector<AA::Student>{};  // Valid empty roster (distinct from
                                        // error)
  }

  auto roster = rosterArray->get<std::vector<AA::Student>>();

  // Sort by class period and name when viewing all periods
  if (!resultObj.contains("class_period")) {
    std::ranges::sort(roster);
  }

  return roster;
}

void AA::Cli::TeacherCli::handlePrintRoster() {
  const auto roster = promptAndFetchRoster();
  if (!roster) {
    return;  // Error or invalid input was already printed by
             // promptAndFetchRoster()
  }
  displayRoster(m_out, *roster);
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

void AA::Cli::TeacherCli::handlePrintOtherTests() {
  const auto subjectOpt = promptForSubject(m_out, m_in, /*allowAll=*/true);
  if (!subjectOpt) {
    return;
  }

  const std::string subject{*subjectOpt};
  const std::string title = subject.empty() ? "Tests from other Teachers"
                                            : ("Other Tests - " + subject);

  runPaginatedMenu<AA::Test>(
      title, "No other tests found.", "Select Test",
      [this, subject](size_t page, size_t pageSize,
                      AA::Client::PaginatedResponse<AA::Test>& out) {
        return m_client.loadPaginatedTests(page, pageSize, out, subject,
                                           m_teacher.getTeacherID());
      },
      [this](const AA::Test& test) {
        m_out << test.getTestName() << " [ID: " << test.getTestID() << "]"
              << " - Subject: " << test.getSubject()
              << " | Due: " << test.getDueDate().toStringWithDay();
      },
      [this](const AA::Test& selectedTest) {
        handleSelectedTest(m_out, selectedTest);
      });
}

void AA::Cli::TeacherCli::assignStudentsToOpenTest(int openTestId,
                                                   bool allowMultiple) {
  const auto roster = promptAndFetchRoster();
  if (!roster || roster->empty()) {
    if (roster && roster->empty()) {
      m_out << "No students in this class.\n";
    }
    return;
  }

  displayRoster(m_out, *roster);

  if (allowMultiple) {
    m_out << std::format(
        "\nEnter student numbers to add to Open Test {} "
        "(e.g. 1,3,5 or 1-4 or 'all', 0 to cancel): ",
        openTestId);
  } else {
    m_out << std::format(
        "\nEnter student number to add to Open Test {} (or 0 to cancel): ",
        openTestId);
  }

  std::string choiceInput;
  if (!std::getline(m_in, choiceInput) || choiceInput == "0") {
    return;
  }

  std::vector<std::size_t> selectedIndices;
  if (allowMultiple) {
    const auto parsed = parseMultiSelectionIndices(choiceInput, roster->size());
    if (!parsed) {
      m_out << "Invalid student selection.\n";
      return;
    }
    selectedIndices = *parsed;
  } else {
    const auto parsed = parseSelectionIndex(choiceInput, roster->size());
    if (!parsed) {
      m_out << "Invalid student selection.\n";
      return;
    }
    selectedIndices.push_back(*parsed);
  }

  nlohmann::json payload;
  if (allowMultiple && selectedIndices.size() > 1) {
    std::vector<std::string> studentIds;
    studentIds.reserve(selectedIndices.size());
    for (const std::size_t idx : selectedIndices) {
      studentIds.push_back((*roster)[idx].getStudentID());
    }

    payload = {{"data", "teacher"},
               {"action", "assign_open_test_multiple"},
               {"payload",
                {{"teacher_id", m_teacher.getTeacherID()},
                 {"open_test_id", openTestId},
                 {"student_ids", std::move(studentIds)}}}};
  } else {
    const AA::Student& student = (*roster)[selectedIndices.front()];
    payload = {{"data", "teacher"},
               {"action", "assign_open_test"},
               {"payload",
                {{"teacher_id", m_teacher.getTeacherID()},
                 {"open_test_id", openTestId},
                 {"student_id", student.getStudentID()}}}};
  }

  const auto res = m_client.sendRequest(payload);
  if (!res.has_value()) {
    m_out << convertJSONErrorToString(
                 makeErrorJson(payload["action"].get<std::string>(),
                               transportErrorMessage(res.error())))
          << '\n';
    return;
  }

  if (res->value("status", "") != "ok") {
    m_out << convertJSONErrorToString(*res) << '\n';
    return;
  }

  std::println(m_out, "Successfully assigned {} student(s) to Open Test {}.",
               selectedIndices.size(), openTestId);
}

void AA::Cli::TeacherCli::handleInsertSingleStudentIntoOpenTest() {
  runPaginatedMenu<AA::OpenTest>(
      "Open Tests", "No open tests found.", "Select Open Test",
      [this](size_t page, size_t pageSize,
             AA::Client::PaginatedResponse<AA::OpenTest>& out) {
        return m_client.loadOpenTestsForTeacher(m_teacher.getTeacherID(), page,
                                                pageSize, out);
      },
      [this](const AA::OpenTest& openTest) {
        m_out << "Test ID: " << openTest.getTestID()
              << " | Due: " << openTest.getDueDate().toStringWithDay()
              << " | Status: " << openTest.getStatus();
      },
      [this](const AA::OpenTest& selectedOpenTest) {
        assignStudentsToOpenTest(selectedOpenTest.getID(),
                                 /*allowMultiple=*/false);
      });
}

void AA::Cli::TeacherCli::handleInsertMultipleStudentsIntoOpenTest() {
  runPaginatedMenu<AA::OpenTest>(
      "Open Tests", "No open tests found.", "Select Open Test",
      [this](size_t page, size_t pageSize,
             AA::Client::PaginatedResponse<AA::OpenTest>& out) {
        return m_client.loadOpenTestsForTeacher(m_teacher.getTeacherID(), page,
                                                pageSize, out);
      },
      [this](const AA::OpenTest& openTest) {
        m_out << "Test ID: " << openTest.getTestID()
              << " | Due: " << openTest.getDueDate().toStringWithDay()
              << " | Status: " << openTest.getStatus();
      },
      [this](const AA::OpenTest& selectedOpenTest) {
        assignStudentsToOpenTest(selectedOpenTest.getID(),
                                 /*allowMultiple=*/true);
      });
}

void AA::Cli::TeacherCli::handleCreateTest() {
  m_out << "\n=== Create New Test ===\n";

  // 1. Gather basic test metadata
  m_out << "Test Name: ";
  std::string testName;
  if (!std::getline(m_in >> std::ws, testName) || testName.empty()) {
    m_out << "Cancelled: Test name cannot be empty.\n";
    return;
  }

  m_out << "Subject: ";
  const auto subjectOpt = promptForSubject(m_out, m_in, /*allowAll=*/false);
  if (!subjectOpt) {
    return;
  }

  m_out << "Description: ";
  std::string description;
  if (!std::getline(m_in >> std::ws, description)) {
    return;
  }

  m_out << "Grade / Difficulty Level (number): ";
  std::string levelInput;
  std::size_t level{0};
  if (std::getline(m_in >> std::ws, levelInput) && !levelInput.empty()) {
    const auto [ptr, ec] = std::from_chars(
        levelInput.data(), levelInput.data() + levelInput.size(), level);
    if (ec != std::errc{} || ptr != levelInput.data() + levelInput.size()) {
      m_out << "Invalid level, defaulting to 0.\n";
      level = 0;
    }
  }

  m_out << "Due Date (YYYY-MM-DD): ";
  std::string dueDateStr;
  if (!std::getline(m_in >> std::ws, dueDateStr) || dueDateStr.empty()) {
    m_out << "Cancelled: Due date cannot be empty.\n";
    return;
  }

  // 2. Construct AA::Test (passing "" auto-generates m_testID via generateID())
  AA::Test newTest(testName, m_teacher, "", level);
  newTest.setSubject(subjectOpt.value());
  newTest.setDescription(description);
  newTest.setDueDate(DT::Date{dueDateStr});

  // 3. Gather QandA items into AA::TestVec and prompt after each pair
  AA::TestVec questions;
  std::size_t qNum{1};
  while (true) {
    m_out << std::format("\nQuestion {}: ", qNum);
    std::string questionText;
    if (!std::getline(m_in >> std::ws, questionText) || questionText.empty()) {
      m_out << "Question cannot be empty.\n";
      continue;
    }

    m_out << "Correct Answer: ";
    std::string answerText;
    if (!std::getline(m_in >> std::ws, answerText) || answerText.empty()) {
      m_out << "Answer cannot be empty. Please re-enter this question.\n";
      continue;
    }

    AA::QandA qa(questionText, answerText);
    qa.setID(qNum);
    qa.setTestID(newTest.getTestID());
    questions.push_back(std::move(qa));
    ++qNum;

    m_out << "Add another question? (y/n): ";
    std::string moreChoice;
    if (!std::getline(m_in >> std::ws, moreChoice)) {
      return;
    }

    if (moreChoice.empty() || (moreChoice[0] != 'y' && moreChoice[0] != 'Y')) {
      break;
    }
  }

  newTest.setTest(questions);

  // 4. Serialize AA::Test via to_json and send to server
  const nlohmann::json createPayload = {{"data", "test"},
                                        {"action", "create"},
                                        {"payload",
                                         {{"test", newTest},
                                          {"test_id", newTest.getTestID()},
                                          {"open_immediately", true}}}};

  const auto createResult = m_client.sendRequest(createPayload);
  if (!createResult.has_value()) {
    m_out << convertJSONErrorToString(makeErrorJson(
                 "create_test", transportErrorMessage(createResult.error())))
          << '\n';
    return;
  }

  const auto& respJson = *createResult;
  if (respJson.value("status", "") != "ok" || !respJson.contains("result") ||
      !respJson["result"].is_object()) {
    const std::string msg = respJson.value("message", "Failed to create test");
    m_out << convertJSONErrorToString(makeErrorJson("create_test", msg))
          << '\n';
    return;
  }

  // 5. Extract the created open_test_id and offer student assignment
  const auto& resultObj = respJson["result"];
  const int openTestId = resultObj.value("open_test_id", 0);

  std::println(m_out, "\nTest '{}' (ID: {}) created successfully!",
               newTest.getTestName(), newTest.getTestID());

  if (openTestId <= 0) {
    return;
  }

  std::println(m_out, "Open Test ID: {}", openTestId);
  m_out << "\nWould you like to assign students to this open test now?\n"
        << "1. Assign a single student\n"
        << "2. Assign multiple students\n"
        << "0. Skip for now\n"
        << "Choice: ";

  std::string assignChoice;
  if (!std::getline(m_in >> std::ws, assignChoice)) {
    return;
  }

  if (assignChoice == "1") {
    assignStudentsToOpenTest(openTestId, /*allowMultiple=*/false);
  } else if (assignChoice == "2") {
    assignStudentsToOpenTest(openTestId, /*allowMultiple=*/true);
  }
}

void AA::Cli::TeacherCli::printMenu() const {
  m_out << "\n=== Teacher CLI ===\n"
        << "1. Log in\n"
        << "2. Roster\n"
        << "3. Your Tests\n"
        << "4. Your Open Tests\n"
        << "5. Other Teachers' Tests\n"
        << "6. Create Test\n"
        << "7. Assign Single Student to Open Test\n"
        << "8. Assign Multiple Students to Open Test\n"
        << "9. Exit\n"
        << "Choice: ";
}

void AA::Cli::TeacherCli::run() {
  if (!m_client.isConnected()) {
    m_out << "Failed to connect to server.\n";
    return;
  }

  auto requireLogin = [this]() -> bool {
    if (!loggedIn()) {
      m_out << "\nLog in required!\n";
      return false;
    }
    return true;
  };

  auto pauseForEnter = [this]() {
    m_out << "\nPress Enter to continue...";
    std::string dummy;
    std::getline(m_in, dummy);
  };

  std::string line;
  while (true) {
    clearScreen();
    printMenu();
    // Use std::getline without >> std::ws so leftover newlines don't affect
    // later prompts
    if (!std::getline(m_in, line)) {
      break;
    }

    if (line == "1") {
      if (loggedIn()) {
        m_out << "You are already logged in\n";
        pauseForEnter();
        continue;
      }
      clearScreen();
      const auto ret = handleLoginPrompt();
      if (!ret) {
        m_out << ret.error().value("message", "Login failed") << "\n";
        pauseForEnter();
        continue;
      }
      m_teacher = *ret;
      m_out << "Log in successful\n";
      pauseForEnter();
    } else if (line == "2") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handlePrintRoster();
      pauseForEnter();
    } else if (line == "3") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handlePrintTeacherTests();
    } else if (line == "4") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handlePrintTeacherOpenTests();
    } else if (line == "5") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handlePrintOtherTests();
    } else if (line == "6") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handleCreateTest();
      pauseForEnter();
    } else if (line == "7") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handleInsertSingleStudentIntoOpenTest();
      pauseForEnter();
    } else if (line == "8") {
      if (!requireLogin()) {
        pauseForEnter();
        continue;
      }
      clearScreen();
      handleInsertMultipleStudentsIntoOpenTest();
      pauseForEnter();
    } else if (line == "9") {
      m_client.disconnect();
      break;
    } else {
      m_out << "Unknown option.\n";
      pauseForEnter();
    }
  }
}
