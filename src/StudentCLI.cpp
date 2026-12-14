// src/StudentCLI.cpp
#include "StudentCLI.h"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <expected>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "Date.h"
#include "Hash.h"
#include "OpenTest.h"
#include "ServerClient.h"
#include "Student.h"
#include "Test.h"
#include "nlohmann/json.hpp"

namespace {
nlohmann::json makeErrorJson(std::string_view action,
                             std::string_view message) {
  return nlohmann::json{
      {"status", "error"},
      {"data", "student"},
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
void clearScreen(std::ostream& out) {
  // \033[2J clears the visible screen
  // \033[1;1H moves the cursor to row 1, column 1
  out << "\033[2J\033[1;1H" << std::flush;
}
std::string_view trim(std::string_view sv) noexcept {
  const auto first = sv.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = sv.find_last_not_of(" \t\r\n");
  return sv.substr(first, last - first + 1);
}
}  // namespace

AA::Cli::StudentCli::StudentCli(Client::ServerClient& client, std::istream& in,
                                std::ostream& out)
    : m_client(client), m_in(in), m_out(out) {}

std::expected<AA::Student, nlohmann::json>
AA::Cli::StudentCli::authenticateStudent(std::string_view studentID,
                                         std::string_view password) {
  if (studentID.empty() || password.empty()) {
    return std::unexpected(
        makeErrorJson("Log in", "Empty student ID or password"));
  }
  const nlohmann::json credsPayload = {
      {"data", "student"},
      {"action", "get_credentials"},
      {"payload", {{"student_id", studentID}}},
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
        makeErrorJson("get_credentials", "Invalid student ID or password"));
  }

  const std::string rawHash = Hash::Hash{}(
      std::string{password} + credsData["salt"].get<std::string>());
  const std::string expectedHash = Hash::toHex(rawHash);

  if (expectedHash != credsData["password"].get<std::string>()) {
    return std::unexpected(
        makeErrorJson("get_credentials", "Invalid student ID or password"));
  }

  const nlohmann::json studentPayload = {
      {"data", "student"},
      {"action", "get"},
      {"payload", {{"student_id", studentID}}},
  };

  const auto studentResult = m_client.sendRequest(studentPayload);
  if (!studentResult.has_value()) {
    return std::unexpected(
        makeErrorJson("get", transportErrorMessage(studentResult.error())));
  }

  const auto& studentJson = *studentResult;
  if (studentJson.value("status", "") != "ok" ||
      !studentJson.contains("result") || !studentJson["result"].is_object()) {
    const std::string msg =
        studentJson.value("message", "Failed to load student profile");
    return std::unexpected(makeErrorJson("get", msg));
  }

  const auto& studentData = studentJson["result"];
  const auto& target =
      studentData.contains("student") && studentData["student"].is_object()
          ? studentData["student"]
          : studentData;

  try {
    return std::expected<AA::Student, nlohmann::json>(target.get<Student>());
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(
        makeErrorJson("get", "Malformed student record in response"));
  }
}

std::expected<AA::Student, nlohmann::json>
AA::Cli::StudentCli::handleLoginPrompt() {
  std::string studentID;
  std::string password;

  m_out << "Student ID: " << std::flush;
  if (!std::getline(m_in, studentID)) {
    return std::unexpected(makeErrorJson("Log in", "Input stream closed"));
  }

  m_out << "Password: " << std::flush;
  if (!std::getline(m_in, password)) {
    return std::unexpected(makeErrorJson("Log in", "Input stream closed"));
  }

  return authenticateStudent(trim(studentID), password);
}

void AA::Cli::StudentCli::handleLogout() {
  m_out << "\nLogging out " << m_student.getName() << "...\n";
  m_student = Student{};
  clearScreen(m_out);
  m_out << "Logged out.\n";
}

std::expected<std::vector<AA::OpenTest>, nlohmann::json>
AA::Cli::StudentCli::fetchStudentOpenTests() {
  const nlohmann::json payload = {
      {"data", "student"},
      {"action", "load_open_tests"},
      {"payload", {{"student_id", m_student.getStudentID()}}},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(
        makeErrorJson("load_open_tests", transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].contains("open_tests")) {
    return std::unexpected(makeErrorJson(
        "load_open_tests", json.value("message", "Failed to load open tests")));
  }

  try {
    return std::expected<std::vector<AA::OpenTest>, nlohmann::json>(
        json["result"]["open_tests"].get<std::vector<AA::OpenTest>>());
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(makeErrorJson(
        "load_open_tests", "Malformed open test list from server"));
  }
}

std::expected<AA::Test, nlohmann::json> AA::Cli::StudentCli::fetchTestByID(
    std::string_view testID) {
  const nlohmann::json payload = {
      {"data", "test"},
      {"action", "load_with_questions"},
      {"payload", {{"test_id", testID}}},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(makeErrorJson("load_with_questions",
                                         transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].contains("test")) {
    return std::unexpected(
        makeErrorJson("load_with_questions",
                      json.value("message", "Failed to load test questions")));
  }

  try {
    return std::expected<AA::Test, nlohmann::json>(
        json["result"]["test"].get<AA::Test>());
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(makeErrorJson("load_with_questions",
                                         "Malformed test payload from server"));
  }
}
void AA::Cli::StudentCli::handleTakeOpenTest() {
  // 1. Fetch open tests assigned to the logged-in student
  auto openTestsRes = fetchStudentOpenTests();
  if (!openTestsRes) {
    m_out << openTestsRes.error().value("message", "Error fetching tests")
          << "\n";
    return;
  }

  std::vector<AA::OpenTest> orderedTests = std::move(*openTestsRes);
  if (orderedTests.empty()) {
    m_out << "You have no open tests available.\n";
    return;
  }

  // 2. Display tests grouped by subject (already ordered by subject in SQL)
  m_out << "=== Open Tests by Subject ===\n";
  std::string_view currentSubject;
  for (std::size_t i = 0; i < orderedTests.size(); ++i) {
    const std::string subject = orderedTests[i].getSubject().empty()
                                    ? "General"
                                    : orderedTests[i].getSubject();
    if (subject != currentSubject) {
      currentSubject = subject;
      m_out << "\n--- " << currentSubject << " ---\n";
    }
    m_out << "\n[" << (i + 1) << "]\n" << orderedTests[i] << "\n";
  }

  // 3. Prompt student to select a test
  m_out << "\nEnter test number to take (or 0 to go back): " << std::flush;

  std::string choiceStr;
  if (!std::getline(m_in, choiceStr)) {
    return;
  }

  const auto cleaned = trim(choiceStr);
  std::size_t choice = 0;
  const auto [ptr, ec] =
      std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), choice);

  if (ec != std::errc{} || ptr != cleaned.data() + cleaned.size() ||
      choice > orderedTests.size()) {
    m_out << "Invalid selection.\n";
    return;
  }
  if (choice == 0) {
    return;
  }

  // Ensure the selected test has not already been submitted
  const auto& selectedOpen = orderedTests[choice - 1];
  if (selectedOpen.getStatus() != "Pending" &&
      selectedOpen.getStatus() != "Open") {
    m_out << "This test is already marked as '" << selectedOpen.getStatus()
          << "' and cannot be retaken.\n";
    return;
  }

  // 4. Fetch full test details and questions for the selected test only
  const auto testRes = fetchTestByID(selectedOpen.getTestID());
  if (!testRes) {
    m_out << testRes.error().value("message", "Could not load test questions")
          << "\n";
    return;
  }

  AA::Test test = *testRes;
  const AA::TestVec& questions = test.getTest();
  if (questions.empty()) {
    m_out << "This test currently has no questions.\n";
    return;
  }

  // 5. Show test overview and confirm before starting the timer
  const int durationMins = selectedOpen.getDuration();
  const bool hasTimeLimit = durationMins > 0;

  clearScreen(m_out);
  m_out << "Test: " << test.getTestName() << " (" << test.getSubject() << ")\n"
        << "Description: " << test.getDescription() << "\n"
        << "Questions: " << questions.size() << " | Duration: "
        << (hasTimeLimit ? std::format("{} mins", durationMins) : "Untimed")
        << "\n"
        << "Due: " << selectedOpen.getDueDate().toStringWithDay() << "\n\n"
        << "Start test now? (y/n): " << std::flush;

  std::string confirm;
  if (!std::getline(m_in, confirm) || trim(confirm) != "y") {
    m_out << "Cancelled.\n";
    return;
  }

  // 6. Initialize countdown timer and run interactive question loop
  const auto startTime = std::chrono::steady_clock::now();
  const auto deadline = startTime + std::chrono::minutes(durationMins);

  bool timeExpired = false;
  std::vector<std::string> studentAnswers(questions.size());

  for (std::size_t i = 0; i < questions.size(); ++i) {
    // Check if time ran out before displaying the next question
    if (hasTimeLimit && std::chrono::steady_clock::now() >= deadline) {
      timeExpired = true;
      break;
    }

    clearScreen(m_out);
    m_out << "Question " << (i + 1) << " of " << questions.size();

    // Display remaining time in MM:SS format if timed
    if (hasTimeLimit) {
      const auto remaining = std::chrono::duration_cast<std::chrono::seconds>(
          deadline - std::chrono::steady_clock::now());
      const auto minsLeft = remaining.count() / 60;
      const auto secsLeft = remaining.count() % 60;
      m_out << std::format("  |  Time Remaining: {:02}:{:02}", minsLeft,
                           secsLeft);
    }

    m_out << "\n----------------------------------------\n"
          << questions[i].getQuestion() << "\n\n"
          << "Your answer (type 'back' for previous, 'quit' to abort): "
          << std::flush;

    std::string ans;
    if (!std::getline(m_in, ans)) {
      return;
    }

    // Check if the deadline passed while the student was typing an answer
    if (hasTimeLimit && std::chrono::steady_clock::now() > deadline) {
      timeExpired = true;
      break;
    }

    const auto trimmedAns = trim(ans);
    if (trimmedAns == "quit") {
      m_out << "Test aborted. No answers were submitted.\n";
      return;
    }
    if (trimmedAns == "back") {
      if (i > 0) {
        i -= 2;  // Loop increment brings index back to i - 1
      } else {
        m_out << "Already at the first question. Press Enter..." << std::flush;
        std::string dummy;
        std::getline(m_in, dummy);
        --i;
      }
      continue;
    }
    if (trimmedAns.empty()) {
      m_out << "Answer cannot be blank. Press Enter to try again..."
            << std::flush;
      std::string dummy;
      std::getline(m_in, dummy);
      --i;
      continue;
    }

    studentAnswers[i] = std::string{trimmedAns};
  }

  if (timeExpired) {
    m_out
        << "\nTime's up! Submitting your completed answers automatically...\n";
  }

  // 7. Grade locally using AA::Test
  const auto studentPtr = std::make_shared<AA::Student>(m_student);
  const DT::Date now{DT::getCurrentTimeLT()};
  test.addStudent(studentPtr);
  test.setStudentTest(studentPtr, studentAnswers, now);
  test.gradeTests();

  const float grade = test.getGrade(studentPtr);
  const auto wrongAnswers =
      test.getWrongAnswers(studentPtr).value_or(std::vector<std::size_t>{});

  // 8. Submit graded results to server (serializing vectors as JSON strings)
  const nlohmann::json submitPayload = {
      {"data", "student"},
      {"action", "return_test"},
      {"payload",
       {
           {"student_id", m_student.getStudentID()},
           {"open_test_id", selectedOpen.getID()},
           {"submission_date", now.toStringSql()},
           {"grade", grade},
           {"status", "Submitted"},
           {"return_test", nlohmann::json(studentAnswers).dump()},
           {"wrong_answers", nlohmann::json(wrongAnswers).dump()},
       }},
  };

  const auto submitRes = m_client.sendRequest(submitPayload);
  if (!submitRes || submitRes->value("status", "") != "ok") {
    const std::string errMsg =
        submitRes ? submitRes->value("message", "Server rejected submission")
                  : std::string{transportErrorMessage(submitRes.error())};
    m_out << "Submission failed: " << errMsg << "\n";
    return;
  }

  // 9. Display final grade summary
  clearScreen(m_out);
  m_out << "=== Test Submitted! ===\n"
        << "Test: " << test.getTestName() << "\n"
        << std::format("Grade: {:.2f}%\n", grade)
        << "Incorrect questions: " << wrongAnswers.size() << " / "
        << questions.size() << "\n";
}

std::expected<std::vector<AA::Cli::StudentCli::ScheduleEntry>, nlohmann::json>
AA::Cli::StudentCli::fetchStudentSchedule() {
  const nlohmann::json payload = {
      {"data", "student"},
      {"action", "load_schedule"},
      {"payload", {{"student_id", m_student.getStudentID()}}},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(
        makeErrorJson("load_schedule", transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].contains("schedule") ||
      !json["result"]["schedule"].is_array()) {
    return std::unexpected(
        makeErrorJson("load_schedule",
                      json.value("message", "Failed to load class schedule")));
  }

  std::vector<ScheduleEntry> schedule;
  try {
    for (const auto& item : json["result"]["schedule"]) {
      ScheduleEntry entry;
      entry.classPeriod = item.value("class_period", 0u);
      entry.subject = item.value("subject", std::string{});
      entry.teacherID = item.value("teacher_id", std::string{});

      // Resolve teacher display name from server
      if (!entry.teacherID.empty()) {
        const nlohmann::json teacherReq = {
            {"data", "teacher"},
            {"action", "get"},
            {"payload", {{"teacher_id", entry.teacherID}}},
        };
        if (const auto teacherRes = m_client.sendRequest(teacherReq);
            teacherRes && teacherRes->value("status", "") == "ok" &&
            teacherRes->contains("result")) {
          const auto& resultObj = (*teacherRes)["result"];
          const auto& target =
              resultObj.contains("teacher") && resultObj["teacher"].is_object()
                  ? resultObj["teacher"]
                  : resultObj;
          const auto teacher = target.get<AA::Teacher>();
          entry.teacherName = teacher.formatDisplayName();
        }
      }

      schedule.push_back(std::move(entry));
    }
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(makeErrorJson(
        "load_schedule", "Malformed schedule payload from server"));
  }

  std::ranges::sort(schedule, {}, &ScheduleEntry::classPeriod);
  return schedule;
}

void AA::Cli::StudentCli::handleViewSchedule() {
  const auto scheduleRes = fetchStudentSchedule();
  if (!scheduleRes) {
    m_out << scheduleRes.error().value("message", "Error loading schedule")
          << "\n";
    return;
  }

  const auto& schedule = *scheduleRes;
  if (schedule.empty()) {
    m_out << "No classes found on your schedule.\n";
    return;
  }

  m_out << "=== Class Schedule for " << m_student.getName() << " ===\n\n"
        << std::format("{:<8} | {:<22} | {}\n", "Period", "Subject", "Teacher")
        << std::string(58, '-') << "\n";

  for (const auto& entry : schedule) {
    const std::string displaySubject =
        entry.subject.empty() ? "N/A" : entry.subject;
    const std::string_view displayTeacher =
        entry.teacherName.empty() ? entry.teacherID : entry.teacherName;
    m_out << std::format("{:<8} | {:<22} | {}\n", entry.classPeriod,
                         displaySubject, displayTeacher);
  }
}

std::expected<std::vector<AA::GradeRecord>, nlohmann::json>
AA::Cli::StudentCli::fetchStudentGrades() {
  const nlohmann::json payload = {
      {"data", "student"},
      {"action", "get_assignments"},
      {"payload", {{"student_id", m_student.getStudentID()}}},
  };

  const auto res = m_client.sendRequest(payload);
  if (!res) {
    return std::unexpected(
        makeErrorJson("get_assignments", transportErrorMessage(res.error())));
  }

  const auto& json = *res;
  if (json.value("status", "") != "ok" || !json.contains("result") ||
      !json["result"].contains("assignments") ||
      !json["result"]["assignments"].is_array()) {
    return std::unexpected(
        makeErrorJson("get_assignments",
                      json.value("message", "Failed to load student grades")));
  }

  try {
    return json["result"]["assignments"].get<std::vector<AA::GradeRecord>>();
  } catch (const nlohmann::json::exception&) {
    return std::unexpected(makeErrorJson(
        "get_assignments", "Malformed grades payload from server"));
  }
}

void AA::Cli::StudentCli::handleViewGrades() {
  const auto gradesRes = fetchStudentGrades();
  if (!gradesRes) {
    m_out << gradesRes.error().value("message", "Error loading grades") << "\n";
    return;
  }

  auto grades = *gradesRes;
  if (grades.empty()) {
    m_out << "No grades recorded yet.\n";
    return;
  }

  // GradeRecord::operator<=> sorts by subject first, then due date
  std::ranges::sort(grades);

  m_out << "=== Grades for " << m_student.getName() << " ===\n\n"
        << std::format("{:<22} | {:<14} | {:<10} | {:<8} | {:<16} | {}\n",
                       "Test / Assignment", "Subject", "Status", "Grade",
                       "Due Date", "Submitted")
        << std::string(96, '-') << "\n";

  double overallTotal = 0.0;
  std::size_t overallGradedCount = 0;

  std::string currentSubject;
  double subjectTotal = 0.0;
  std::size_t subjectGradedCount = 0;

  auto printSubjectSummary = [&]() {
    if (currentSubject.empty()) {
      return;
    }
    if (subjectGradedCount > 0) {
      const double subAvg =
          subjectTotal / static_cast<double>(subjectGradedCount);
      m_out << std::format("  >> {} Average: {:.2f}% ({} graded)\n",
                           currentSubject, subAvg, subjectGradedCount);
    } else {
      m_out << std::format("  >> {} Average: -- (no graded items)\n",
                           currentSubject);
    }
    m_out << std::string(96, '-') << "\n";
  };

  for (const auto& record : grades) {
    const std::string subject =
        record.getSubject().empty() ? "General" : record.getSubject();

    // When moving to a new subject, print the previous subject's average
    if (subject != currentSubject) {
      printSubjectSummary();
      currentSubject = subject;
      subjectTotal = 0.0;
      subjectGradedCount = 0;
    }

    const std::string_view name = record.getTestName().empty()
                                      ? record.getTestID()
                                      : record.getTestName();
    const std::string status =
        record.getStatus().empty() ? "Pending" : record.getStatus();

    const bool isCompleted = (status != "Pending" && status != "Open");
    const std::string gradeStr =
        isCompleted ? std::format("{:>6.2f}%", record.getGrade()) : "   --  ";
    const std::string submittedStr =
        isCompleted ? record.getSubmissionDate().toStringWithDay() : "--";

    if (isCompleted) {
      const double gradeVal = static_cast<double>(record.getGrade());
      subjectTotal += gradeVal;
      ++subjectGradedCount;
      overallTotal += gradeVal;
      ++overallGradedCount;
    }

    m_out << std::format("{:<22} | {:<14} | {:<10} | {:<8} | {:<16} | {}\n",
                         name, subject, status, gradeStr,
                         record.getDueDate().toStringWithDay(), submittedStr);
  }

  // Print the final subject's average
  printSubjectSummary();

  if (overallGradedCount > 0) {
    const double overallAvg =
        overallTotal / static_cast<double>(overallGradedCount);
    m_out << std::format("Overall Grade Average: {:.2f}% ({} of {} graded)\n",
                         overallAvg, overallGradedCount, grades.size());
  } else {
    m_out << "No completed tests graded yet.\n";
  }
}

void AA::Cli::StudentCli::printMenu() const {
  m_out << "\n=== Student CLI ===\n"
        << "1. Log in\n"
        << "2. View / Take Open Test\n"
        << "3. View Class Schedule\n"
        << "4. View Grades\n"
        << "5. Log out\n"
        << "6. Exit\n"
        << "Choice: " << std::flush;
}

void AA::Cli::StudentCli::run() {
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
      m_student = std::move(*ret);
      m_out << "Log in successful\n";
      pauseForEnter();
    } else if (choice == "2") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleTakeOpenTest();
      pauseForEnter();
    } else if (choice == "3") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleViewSchedule();
      pauseForEnter();
    } else if (choice == "4") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      clearScreen(m_out);
      handleViewGrades();
      pauseForEnter();
    } else if (choice == "5") {
      if (!ensureLoggedIn()) {
        pauseForEnter();
        continue;
      }
      handleLogout();
      pauseForEnter();
    } else if (choice == "6") {
      break;
    } else {
      m_out << "Unknown option.\n";
      pauseForEnter();
    }
  }
  m_client.disconnect();
}
