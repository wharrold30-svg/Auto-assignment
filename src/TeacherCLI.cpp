// src/TeacherCLI.cpp
#include "TeacherCLI.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <exception>
#include <expected>
#include <format>
#include <iostream>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Hash.h"
#include "OpenTest.h"
#include "Report.h"
#include "ServerClient.h"
#include "Student.h"
#include "Teacher.h"
#include "Test.h"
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

  // Ensure name column is at least wide enough for the "Student Name" header
  const std::size_t nameSize{
      std::max<std::size_t>(AA::maxNameSize(roster), 12)};
  auto outIt = std::ostreambuf_iterator<char>(out);

  // Header row and divider
  std::format_to(outIt, "\n{:>5}  {:>6}  {:<{}} | Grades & GPA\n", "#",
                 "Period", "Student Name", nameSize);
  std::format_to(outIt, "{:-<{}}\n", "", 5 + 2 + 6 + 2 + nameSize + 15);

  std::size_t num{1};
  for (const auto& student : roster) {
    std::format_to(
        outIt, "{:>5}) {:>6}  {:<{}} | ", num, student.getClassPeriod(),
        std::format("{} {}", student.getLName(), student.getFName()), nameSize);
    ++num;

    for (const auto& test : student.getTests()) {
      std::format_to(outIt, " {} : {} | ", test.getTestName(), test.getGrade());
    }

    std::format_to(outIt, " GPA: {:.2f}\n", student.calculateGPA());
  }
}

void printSelectedTest(std::ostream& out, const AA::Test& test) { out << test; }

void printSelectedOpenTest(std::ostream& out, const AA::OpenTest& test) {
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

void clearScreen(std::ostream& out) {
  // \033[2J clears the visible screen
  // \033[1;1H moves the cursor to row 1, column 1
  out << "\033[2J\033[1;1H" << std::flush;
}

template <typename T, typename FetchFn, typename PrintFn, typename SelectFn>
void runPaginatedMenu(const std::string& title, const std::string& emptyMessage,
                      const std::string& selectLabel, FetchFn fetchPage,
                      PrintFn printItem, SelectFn onSelect, std::ostream& out,
                      std::istream& in) {
  size_t currentPage = 1;
  const size_t pageSize = 5;

  while (true) {
    AA::Client::PaginatedResponse<T> pageData;

    // 1. Fetch current page from server
    if (!fetchPage(currentPage, pageSize, pageData)) {
      out << "\n[Error] Failed to load " << title << " from server.\n";
      return;
    }

    if (pageData.totalItems == 0) {
      out << "\n" << emptyMessage << "\n";
      return;
    }
    if (pageData.tests.empty()) {
      out << "\nNo tests at this time\n";
      return;
    }

    // Clamp page if items were deleted on the server while browsing
    if (currentPage > pageData.totalPages) {
      currentPage = pageData.totalPages;
      continue;
    }

    // 2. Render current page
    out << "\n========================================\n";
    out << " " << title << " (Page " << pageData.page << " of "
        << pageData.totalPages << " | Total: " << pageData.totalItems << ")\n";
    out << "========================================\n";

    for (size_t i = 0; i < pageData.tests.size(); ++i) {
      out << (i + 1) << ". ";
      printItem(pageData.tests[i]);
      out << "\n";
    }

    // 3. Render navigation controls
    out << "\nOptions: ";
    if (currentPage > 1) out << "[P]revious  ";
    if (currentPage < pageData.totalPages) out << "[N]ext  ";
    if (pageData.totalPages > 1) out << "[S]elect Page  ";
    out << "[1-" << pageData.tests.size() << "] " << selectLabel
        << "  [Q]uit\n> ";

    std::string input;
    if (!std::getline(in, input)) {
      break;  // Exit cleanly on EOF
    }
    if (input.empty()) continue;

    char cmd =
        static_cast<char>(std::tolower(static_cast<unsigned char>(input[0])));

    if (cmd == 'n') {
      if (currentPage < pageData.totalPages) {
        ++currentPage;
        // Only clear the screen if page actually changes
        clearScreen(out);
      } else {
        out << "Already on the last page.\n";
      }
    } else if (cmd == 'p') {
      if (currentPage > 1) {
        --currentPage;
        // Only clear the screen if page actually changes
        clearScreen(out);
      } else {
        out << "Already on the first page.\n";
      }
    } else if (cmd == 's') {
      if (pageData.totalPages <= 1) {
        out << "Only 1 page is available.\n";
        continue;
      }

      out << "Enter page number (1-" << pageData.totalPages << "): ";
      std::string pageInput;
      if (!std::getline(in, pageInput)) {
        break;
      }

      try {
        size_t targetPage = std::stoul(pageInput);
        if (targetPage >= 1 && targetPage <= pageData.totalPages) {
          if (targetPage != currentPage) {
            currentPage = targetPage;
            clearScreen(out);
          }

        } else {
          out << "Page must be between 1 and " << pageData.totalPages << ".\n";
        }
      } catch (const std::exception&) {
        out << "Invalid page number.\n";
      }
    } else if (cmd == 'q') {
      break;
    } else {
      try {
        std::size_t idx;
        std::size_t selection = std::stoul(input, &idx);
        if (selection >= 1 && selection <= pageData.tests.size() &&
            idx == input.size()) {
          const T& selectedItem = pageData.tests[selection - 1];
          // Only clear the screen if a valid item number was selected
          clearScreen(out);
          onSelect(selectedItem);
        } else {
          out << "Please enter a number between 1 and " << pageData.tests.size()
              << ".\n";
        }
      } catch (const std::exception&) {
        out << "Unrecognized command.\n";
      }
    }
  }
}
}  // namespace

AA::Cli::TeacherCli::TeacherCli(Client::ServerClient& client, std::istream& in,
                                std::ostream& out)
    : m_client(client), m_in(in), m_out(out) {}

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

  const std::string rawHash = Hash::Hash{}(
      std::string{password} + credsData["salt"].get<std::string>());
  const std::string expectedHash = Hash::toHex(rawHash);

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

void AA::Cli::TeacherCli::deleteSelectedTest(const AA::Test& test) {
  m_out << "WARNING: Permanently delete Test \"" << test.getTestName()
        << "\" (ID: " << test.getTestID() << ")? [y/N]: ";

  std::string confirm;
  if (!std::getline(m_in, confirm) || confirm.empty() ||
      std::tolower(static_cast<unsigned char>(confirm[0])) != 'y') {
    m_out << "Deletion cancelled.\n";
    return;
  }

  if (m_client.deleteTest(test.getTestID(), m_teacher.getTeacherID())) {
    m_out << "Test \"" << test.getTestName() << "\" has been deleted.\n";
  } else {
    m_out << "[Error] Failed to delete test (it may have active open tests or "
             "unauthorized access).\n";
  }
}

void AA::Cli::TeacherCli::editSelectedTest(AA::Test test) {
  // Ensure teacher is attached to the Test object before serializing
  if (test.getTeacher().empty()) {
    test.setTeacher(m_teacher);
  }

  while (true) {
    m_out << "\n========================================\n"
          << "Editing Test: " << test.getTestName() << " [" << test.getTestID()
          << "]\n"
          << "========================================\n"
          << "  1. Name        : " << test.getTestName() << "\n"
          << "  2. Subject     : " << test.getSubject() << "\n"
          << "  3. Description : " << test.getDescription() << "\n"
          << "  4. Level       : " << test.getLevel() << "\n"
          << "  5. Edit an existing question (" << test.getTest().size()
          << " total)\n"
          << "  6. Add a question\n"
          << "  7. Remove a question\n"
          << "  S. Save changes\n"
          << "  0. Cancel (discard changes)\n"
          << "> ";

    std::string choice;
    if (!std::getline(m_in, choice) || choice.empty()) {
      continue;
    }

    char cmd =
        static_cast<char>(std::tolower(static_cast<unsigned char>(choice[0])));

    if (cmd == '1') {
      m_out << "New name (leave blank to keep \"" << test.getTestName()
            << "\"): ";
      std::string val;
      if (std::getline(m_in, val) && !val.empty()) {
        test.setTestName(val);
      }
    } else if (cmd == '2') {
      m_out << "New subject (leave blank to keep \"" << test.getSubject()
            << "\"): ";

      const auto subjectOpt = promptForSubject(m_out, m_in, /*allowAll=*/false);
      if (!subjectOpt) {
        return;
      }

      const std::string subject{*subjectOpt};
      if (!subject.empty()) {
        test.setSubject(subject);
      }
    } else if (cmd == '3') {
      m_out << "New description (leave blank to keep current): ";
      std::string val;
      if (std::getline(m_in, val) && !val.empty()) {
        test.setDescription(val);
      }
    } else if (cmd == '4') {
      m_out << "New level (current: " << test.getLevel() << "): ";
      std::string val;
      if (std::getline(m_in, val) && !val.empty()) {
        try {
          test.setLevel(std::stoul(val));
        } catch (const std::exception&) {
          m_out << "Invalid level.\n";
        }
      }
    } else if (cmd == '5') {
      TestVec questions = test.getTest();
      if (questions.empty()) {
        m_out << "This test has no questions to edit.\n";
        continue;
      }
      for (size_t i = 0; i < questions.size(); ++i) {
        m_out << "  " << (i + 1) << ". Q: " << questions[i].getQuestion()
              << " | A: " << questions[i].getAnswer() << "\n";
      }
      m_out << "Question number to edit (1-" << questions.size() << "): ";
      std::string qIdxStr;
      if (!std::getline(m_in, qIdxStr) || qIdxStr.empty()) continue;

      try {
        size_t idx = std::stoul(qIdxStr);
        if (idx < 1 || idx > questions.size()) {
          m_out << "Out of range.\n";
          continue;
        }
        AA::QandA& qa = questions[idx - 1];
        m_out << "New question (blank to keep): ";
        std::string newQ;
        if (std::getline(m_in, newQ) && !newQ.empty()) {
          qa.setQuestion(newQ);
        }
        m_out << "New answer (blank to keep): ";
        std::string newA;
        if (std::getline(m_in, newA) && !newA.empty()) {
          qa.setAnswer(newA);
        }
        test.setTest(questions);
      } catch (const std::exception&) {
        m_out << "Invalid number.\n";
      }
    } else if (cmd == '6') {
      m_out << "Question text: ";
      std::string qText;
      if (!std::getline(m_in, qText) || qText.empty()) continue;

      m_out << "Answer text: ";
      std::string aText;
      if (!std::getline(m_in, aText) || aText.empty()) continue;

      TestVec questions = test.getTest();
      AA::QandA qa(qText, aText);
      qa.setTestID(test.getTestID());
      questions.push_back(std::move(qa));
      test.setTest(questions);
      m_out << "Question added.\n";
    } else if (cmd == '7') {
      TestVec questions = test.getTest();
      if (questions.empty()) {
        m_out << "No questions to remove.\n";
        continue;
      }
      for (size_t i = 0; i < questions.size(); ++i) {
        m_out << "  " << (i + 1) << ". " << questions[i].getQuestion() << "\n";
      }
      m_out << "Question number to remove (1-" << questions.size() << "): ";
      std::string qIdxStr;
      if (!std::getline(m_in, qIdxStr) || qIdxStr.empty()) continue;

      try {
        size_t idx = std::stoul(qIdxStr);
        if (idx >= 1 && idx <= questions.size()) {
          questions.erase(questions.begin() + static_cast<long>(idx - 1));
          test.setTest(questions);
          m_out << "Question removed.\n";
        } else {
          m_out << "Out of range.\n";
        }
      } catch (const std::exception&) {
        m_out << "Invalid number.\n";
      }
    } else if (cmd == 's') {
      if (m_client.updateTest(test, m_teacher.getTeacherID())) {
        m_out << "Test \"" << test.getTestName()
              << "\" updated successfully.\n";
      } else {
        m_out << "[Error] Failed to save test changes.\n";
      }
      return;
    } else if (cmd == '0') {
      m_out << "Changes discarded.\n";
      return;
    } else {
      m_out << "Invalid option.\n";
    }
  }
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
        m_out << "[" << test.getTestID() << "] " << test.getTestName()
              << " | Subject: " << test.getSubject();
      },
      // 3. Handle selection
      [this](const AA::Test& selectedTest) {
        m_out << "\n========================================\n"
              << selectedTest << "\n"
              << "========================================\n"
              << "What would you like to do?\n"
              << "  1. Open test for a class\n"
              << "  2. Edit test\n"
              << "  3. Delete test\n"
              << "  0. Back to tests list\n"
              << "> ";

        std::string choice;
        if (!std::getline(m_in, choice) || choice.empty()) {
          return;
        }

        if (choice == "1") {
          openExistingTestForClass(selectedTest);
        } else if (choice == "2") {
          editSelectedTest(selectedTest);
        } else if (choice == "3") {
          deleteSelectedTest(selectedTest);
        } else if (choice == "0") {
          return;
        } else {
          m_out << "Invalid choice.\n";
        }
      },
      m_out, m_in);
}

void AA::Cli::TeacherCli::closeSelectedTest(const AA::OpenTest& openTest) {
  m_out << "Are you sure you want to close Open Test #" << openTest.getID()
        << " (" << openTest.getTestID() << ") early? [y/N]: ";

  std::string confirm;
  if (!std::getline(m_in, confirm) || confirm.empty() ||
      std::tolower(static_cast<unsigned char>(confirm[0])) != 'y') {
    m_out << "Action cancelled.\n";
    return;
  }

  if (m_client.closeOpenTest(openTest.getID(), m_teacher.getTeacherID())) {
    m_out << "Open Test #" << openTest.getID() << " has been closed.\n";
  } else {
    m_out << "[Error] Failed to close Open Test #" << openTest.getID() << ".\n";
  }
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
        printSelectedOpenTest(m_out, selectedOpenTest);

        m_out << "\nWhat would you like to do?\n"
              << "  1. Add a single student\n"
              << "  2. Add multiple students\n"
              << "  3. Close test early\n"
              << "  0. Back to open tests list\n"
              << "> ";

        std::string choice;
        if (!std::getline(m_in, choice) || choice.empty()) {
          return;
        }

        if (choice == "1") {
          assignStudentsToOpenTest(selectedOpenTest.getID(), false);
        } else if (choice == "2") {
          assignStudentsToOpenTest(selectedOpenTest.getID(), true);
        } else if (choice == "3") {
          closeSelectedTest(selectedOpenTest);
        } else if (choice == "0") {
          return;
        } else {
          m_out << "Invalid choice.\n";
        }
      },
      m_out, m_in);
}

void AA::Cli::TeacherCli::promptAssignStudentsAfterOpen(int openTestId) {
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

void AA::Cli::TeacherCli::openExistingTestForClass(const AA::Test& sourceTest) {
  m_out << "\nOpen this test for your class? (y/n): ";
  std::string confirm;
  if (!std::getline(m_in >> std::ws, confirm) || confirm.empty() ||
      (confirm[0] != 'y' && confirm[0] != 'Y')) {
    return;
  }

  m_out << "Due Date (Valid date/time string formats accepted by "
           "DT::Date::validateDateTime():\n"
           "  1. RFC 5322 with weekday    : \"Day, DD Mon YYYY HH:MM:SS "
           "+HHMM\"   (e.g., \"Wed, 18 Nov 2026 14:30:00 +0000\")\n"
           "  2. RFC 5322 without weekday : \"DD Mon YYYY HH:MM:SS +HHMM\"     "
           "   (e.g., \"18 Nov 2026 14:30:00 +0000\")\n"
           "  3. SQL / Log format         : \"YYYY-MM-DD HH:MM:SS[.ffffff]\"   "
           " (e.g., \"2026-11-18 14:30:00\")\n"
           "  4. ISO 8601 / RFC 3339      : \"YYYY-MM-DDTHH:MM:SS[.ffffff]Z\"  "
           " (e.g., \"2026-11-18T14:30:00Z\" or with \"+HHMM\"/\"-HHMM\")\n"
           "Note: A date-only string without a time component (such as "
           "\"2026-11-18\") is not currently accepted.\n"
           "): ";
  std::string dueDateStr;
  if (!std::getline(m_in, dueDateStr)) {
    m_out << "Cancelled: Failed to read due date.\n";
    return;
  }

  const auto first = dueDateStr.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    m_out << "Cancelled: Due date cannot be empty.\n";
    return;
  }
  const auto last = dueDateStr.find_last_not_of(" \t\r\n");
  dueDateStr = dueDateStr.substr(first, last - first + 1);

  m_out << "Duration in minutes (0 for untimed): ";
  std::string durationStr;
  int duration{0};
  if (std::getline(m_in >> std::ws, durationStr) && !durationStr.empty()) {
    const auto [ptr, ec] = std::from_chars(
        durationStr.data(), durationStr.data() + durationStr.size(), duration);
    if (ec != std::errc{} || ptr != durationStr.data() + durationStr.size() ||
        duration < 0) {
      m_out << "Invalid duration, defaulting to 0.\n";
      duration = 0;
    }
  }

  // Construct AA::OpenTest so to_json matches extractOpenTest() on the server
  AA::OpenTest newOpenTest;
  newOpenTest.setTestID(sourceTest.getTestID());
  newOpenTest.setTeacherID(m_teacher.getTeacherID());
  try {
    newOpenTest.setDueDate(DT::Date{dueDateStr});
  } catch (const DT::DateError& err) {
    m_out << "Invalid due date (" << err.what() << "). Operation cancelled.\n";
    return;
  }
  newOpenTest.setDuration(duration);

  const nlohmann::json openPayload = {
      {"data",
       "test"},  // Match the route that dispatches to handleSaveOpenTest
      {"action", "save_open_test"},
      {"payload", {{"open_test", newOpenTest}}}};

  const auto openResult = m_client.sendRequest(openPayload);
  if (!openResult.has_value()) {
    m_out << convertJSONErrorToString(makeErrorJson(
                 "save_open_test", transportErrorMessage(openResult.error())))
          << '\n';
    return;
  }

  const auto& respJson = *openResult;
  if (respJson.value("status", "") != "ok" || !respJson.contains("result") ||
      !respJson["result"].is_object()) {
    const std::string msg =
        respJson.value("message", "Failed to save open test");
    m_out << convertJSONErrorToString(makeErrorJson("save_open_test", msg))
          << '\n';
    return;
  }

  const auto& resultObj = respJson["result"];
  int openTestId = resultObj.value("open_test_id", 0);
  if (openTestId <= 0 && resultObj.contains("open_test") &&
      resultObj["open_test"].is_object()) {
    openTestId = resultObj["open_test"].value("id", 0);
  }

  std::println(m_out, "\nTest '{}' (ID: {}) opened for your class!",
               sourceTest.getTestName(), sourceTest.getTestID());

  promptAssignStudentsAfterOpen(openTestId);
}

void AA::Cli::TeacherCli::handlePrintOtherTests() {
  const auto subjectOpt = promptForSubject(m_out, m_in, /*allowAll=*/true);
  if (!subjectOpt) {
    return;
  }

  const std::string subject{*subjectOpt};
  const std::string title = subject.empty() ? "Tests from Other Teachers"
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
              << " | Created: " << test.getCreationDate().toStringWithDay();
      },
      [this](const AA::Test& selectedTest) {
        printSelectedTest(m_out, selectedTest);
        openExistingTestForClass(selectedTest);
      },
      m_out, m_in);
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
      },
      m_out, m_in);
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
      },
      m_out, m_in);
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

  // 2. Construct AA::Test (m_creationDate is set automatically; no due date
  // yet)
  AA::Test newTest(testName, m_teacher, "", level);
  newTest.setSubject(subjectOpt.value());
  newTest.setDescription(description);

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

  // 4. Persist test + questions using TestHandler's "save_with_questions"
  // action
  const nlohmann::json createPayload = {{"data", "test"},
                                        {"action", "save_with_questions"},
                                        {"payload", {{"test", newTest}}}};

  const auto createResult = m_client.sendRequest(createPayload);
  if (!createResult.has_value()) {
    m_out << convertJSONErrorToString(
                 makeErrorJson("save_with_questions",
                               transportErrorMessage(createResult.error())))
          << '\n';
    return;
  }

  const auto& respJson = *createResult;
  if (respJson.value("status", "") != "ok") {
    const std::string msg = respJson.value("message", "Failed to create test");
    m_out << convertJSONErrorToString(makeErrorJson("save_with_questions", msg))
          << '\n';
    return;
  }

  std::println(m_out, "\nTest '{}' (ID: {}) created on {}!",
               newTest.getTestName(), newTest.getTestID(),
               newTest.getCreationDate().toStringWithDay());

  // 5. Offer to open the test now (prompts for due date & student assignment)
  openExistingTestForClass(newTest);
}

void AA::Cli::TeacherCli::displayGradebook(std::vector<AA::Student>& roster) {
  if (roster.empty()) {
    std::println(m_out, "No students in this class");
    return;
  }

  while (true) {
    // 1. Collect all unique test names across the roster
    std::set<std::string> uniqueTests;
    for (const auto& student : roster) {
      for (const auto& test : student.getTests()) {
        uniqueTests.insert(test.getTestName());
      }
    }
    const std::vector<std::string> testColumns(uniqueTests.begin(),
                                               uniqueTests.end());

    // 2. Calculate column widths
    const std::size_t nameWidth =
        std::max<std::size_t>(AA::maxNameSize(roster), 12);

    std::vector<std::size_t> colWidths;
    colWidths.reserve(testColumns.size());
    for (const auto& testName : testColumns) {
      colWidths.push_back(std::max<std::size_t>(testName.size(), 6));
    }

    auto outIt = std::ostreambuf_iterator<char>(m_out);

    // 3. Header Row
    std::format_to(outIt, "\n{:>4}  {:>6}  {:<{}}", "#", "Period",
                   "Student Name", nameWidth);
    for (std::size_t i = 0; i < testColumns.size(); ++i) {
      std::format_to(outIt, " | {:^{}}", testColumns[i], colWidths[i]);
    }
    std::format_to(outIt, " | {:>6}\n", "Avg");

    // 4. Divider Line
    std::size_t totalWidth = 4 + 2 + 6 + 2 + nameWidth + 3 + 6;
    for (std::size_t w : colWidths) {
      totalWidth += 3 + w;
    }
    std::format_to(outIt, "{:-<{}}\n", "", totalWidth);

    // 5. Rows + collect per-test entries for AA::Report
    std::map<std::string, std::vector<std::pair<std::string, float>>>
        scoresByTest;

    std::size_t rowNum{1};
    for (const auto& student : roster) {
      const std::string fullName = student.getName();

      std::map<std::string, float> studentScores;
      for (const auto& test : student.getTests()) {
        const float grade = test.getGrade();
        studentScores[test.getTestName()] = grade;
        scoresByTest[test.getTestName()].emplace_back(fullName, grade);
      }

      std::format_to(outIt, "{:>4}) {:>6}  {:<{}}", rowNum++,
                     student.getClassPeriod(), fullName, nameWidth);

      for (std::size_t i = 0; i < testColumns.size(); ++i) {
        if (const auto it = studentScores.find(testColumns[i]);
            it != studentScores.end()) {
          std::format_to(outIt, " | {:>{}.1f}", it->second, colWidths[i]);
        } else {
          std::format_to(outIt, " | {:>{}}", "--", colWidths[i]);
        }
      }

      std::format_to(outIt, " | {:>6.2f}\n", student.calculateGPA());
    }

    if (testColumns.empty()) {
      m_out << "\nNo recorded test grades for this roster.\n";
      return;
    }

    // 6. Summary Stats Footer powered by AA::Report
    std::format_to(outIt, "{:-<{}}\n", "", totalWidth);

    std::vector<AA::Report> reports;
    reports.reserve(testColumns.size());
    for (const auto& testName : testColumns) {
      reports.emplace_back(scoresByTest[testName]);
    }

    auto printStatRow = [&](std::string_view label, auto statGetter) {
      std::format_to(outIt, "{:>4}  {:>6}  {:<{}}", "", "", label, nameWidth);
      for (std::size_t i = 0; i < reports.size(); ++i) {
        std::format_to(outIt, " | {:>{}.1f}", statGetter(reports[i]),
                       colWidths[i]);
      }
      std::format_to(outIt, " |\n");
    };

    printStatRow("Mean", [](const AA::Report& r) { return r.mean(); });
    printStatRow("Median", [](const AA::Report& r) { return r.meadian(); });
    printStatRow("Std Dev", [](const AA::Report& r) { return r.sd(); });
    printStatRow("Pass %",
                 [](const AA::Report& r) { return r.passPercentage(); });

    // 7. Integrated Gradebook Actions
    m_out << "\nGradebook Options:\n"
          << "  1. View detailed report for a test\n"
          << "  2. Update a student's grade\n"
          << "  0. Return to menu\n"
          << "Choice: ";

    std::string actionChoice;
    if (!std::getline(m_in, actionChoice)) {
      return;
    }

    const auto first = actionChoice.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
      m_out << "Invalid choice.\n";
      continue;
    }
    const auto last = actionChoice.find_last_not_of(" \t\r\n");
    const std::string_view trimmed =
        std::string_view{actionChoice}.substr(first, last - first + 1);

    if (trimmed == "0") {
      return;
    } else if (trimmed == "1") {
      m_out << "\nSelect test for detailed report (0 to cancel):\n";
      for (std::size_t i = 0; i < testColumns.size(); ++i) {
        std::println(m_out, "  {}. {}", i + 1, testColumns[i]);
      }
      m_out << "Choice: ";

      std::string testChoice;
      if (!std::getline(m_in, testChoice) || testChoice == "0") {
        continue;
      }

      if (const auto idx =
              parseSelectionIndex(testChoice, testColumns.size())) {
        std::println(m_out, "\n=== Report: {} ===", testColumns[*idx]);
        m_out << reports[*idx];
      } else {
        m_out << "Invalid test selection.\n";
      }
    } else if (trimmed == "2") {
      m_out << std::format("\nSelect student number (1-{}, or 0 to cancel): ",
                           roster.size());
      std::string studentChoice;
      if (!std::getline(m_in, studentChoice) || studentChoice == "0") {
        continue;
      }

      const auto studentIdx = parseSelectionIndex(studentChoice, roster.size());
      if (!studentIdx) {
        m_out << "Invalid student selection.\n";
        continue;
      }

      auto& student = roster[*studentIdx];
      const auto& tests = student.getTests();
      if (tests.empty()) {
        m_out << student.getName() << " has no recorded tests to update.\n";
        continue;
      }

      m_out << "\nTests for " << student.getName() << ":\n";
      for (std::size_t i = 0; i < tests.size(); ++i) {
        std::println(m_out, "  {}. {} [{}] ({}) - Current Grade: {:.1f}", i + 1,
                     tests[i].getTestName(), tests[i].getTestID(),
                     tests[i].getDate().toStringWithDay(), tests[i].getGrade());
      }
      m_out << std::format("Select test number (1-{}, or 0 to cancel): ",
                           tests.size());

      std::string testChoice;
      if (!std::getline(m_in, testChoice) || testChoice == "0") {
        continue;
      }

      const auto testIdx = parseSelectionIndex(testChoice, tests.size());
      if (!testIdx) {
        m_out << "Invalid test selection.\n";
        continue;
      }

      // Copy metadata before mutating student's test vector
      const std::string testID = tests[*testIdx].getTestID();
      const std::string testName = tests[*testIdx].getTestName();
      const DT::Date testDate = tests[*testIdx].getDate();
      const float currentGrade = tests[*testIdx].getGrade();

      m_out << std::format("Enter new grade for '{}' (current {:.1f}, 0-100): ",
                           testName, currentGrade);

      std::string gradeInput;
      if (!std::getline(m_in, gradeInput) || gradeInput.empty()) {
        m_out << "Update cancelled.\n";
        continue;
      }

      float newGrade{0.0f};
      try {
        std::size_t processed{0};
        newGrade = std::stof(gradeInput, &processed);
        if (processed != gradeInput.size() || newGrade < 0.0f ||
            newGrade > 100.0f) {
          m_out << "Invalid grade: must be between 0 and 100.\n";
          continue;
        }
      } catch (const std::exception&) {
        m_out << "Invalid grade format.\n";
        continue;
      }

      if (m_client.updateStudentGrade(m_teacher.getTeacherID(),
                                      student.getStudentID(), testID,
                                      newGrade)) {
        if (!testID.empty()) {
          student.removeTestByID(testID);
        } else {
          student.removeTest(testName, testDate);
        }
        student.addTest(testID, testName, newGrade, testDate);

        clearScreen(m_out);
        std::println(m_out, "Updated {}'s grade on '{}' to {:.1f}.",
                     student.getName(), testName, newGrade);
      } else {
        m_out << "[Error] Failed to update grade on server.\n";
      }
    } else {
      m_out << "Invalid choice.\n";
    }
  }
}

void AA::Cli::TeacherCli::handlePrintGradebook() {
  auto roster = promptAndFetchRoster();
  if (!roster) {
    return;
  }
  displayGradebook(*roster);
}

void AA::Cli::TeacherCli::handleLogout() {
  m_out << "\nLogging out " << m_teacher.getName() << "...\n";
  m_teacher = Teacher{};
  clearScreen(m_out);
  m_out << "You have been logged out.\n";
}

void AA::Cli::TeacherCli::printMenu() const {
  m_out << "\n=== Teacher CLI ===\n"
        << "1. Log in\n"
        << "2. Roster\n"
        << "3. Gradebook\n"
        << "4. Your Tests\n"
        << "5. Your Open Tests\n"
        << "6. Tests from Other Teachers\n"
        << "7. Create Test\n"
        << "8. Assign Single Student to Open Test\n"
        << "9. Assign Multiple Students to Open Test\n"
        << "10. Log out\n"
        << "11. Exit\n"
        << "Choice: ";
}

void AA::Cli::TeacherCli::run() {
  if (!m_client.isConnected()) {
    m_out << "Failed to connect to server.\n";
    return;
  }

  auto ensureLoggedIn = [this]() -> bool {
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
    clearScreen(m_out);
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
      clearScreen(m_out);
      const auto ret = handleLoginPrompt();
      if (!ret) {
        m_out << ret.error().value("message", "Login failed") << "\n";
        pauseForEnter();
        continue;
      }
      m_teacher = std::move(*ret);
      m_out << "Log in successful\n";
      pauseForEnter();
    } else if (line == "2") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handlePrintRoster();
      pauseForEnter();
    } else if (line == "3") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handlePrintGradebook();
      pauseForEnter();
    } else if (line == "4") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handlePrintTeacherTests();
    } else if (line == "5") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handlePrintTeacherOpenTests();
    } else if (line == "6") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handlePrintOtherTests();
    } else if (line == "7") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleCreateTest();
      pauseForEnter();
    } else if (line == "8") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleInsertSingleStudentIntoOpenTest();
      pauseForEnter();
    } else if (line == "9") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleInsertMultipleStudentsIntoOpenTest();
      pauseForEnter();
    } else if (line == "10") {
      if (!loggedIn()) {
        m_out << "\nNo teacher is currently logged in.\n";
        pauseForEnter();
        continue;
      }

      handleLogout();
      pauseForEnter();
    } else if (line == "11") {
      break;
    } else {
      m_out << "Unknown option.\n";
      pauseForEnter();
    }
  }
  m_client.disconnect();
}
