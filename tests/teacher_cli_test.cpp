#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Connection.h"
#include "Date.h"
#include "Hash.h"
#include "OpenTest.h"
#include "School.h"
#include "ServerClient.h"
#include "Student.h"
#include "Teacher.h"
#include "TeacherCLI.h"
#include "Test.h"
#include "nlohmann/json.hpp"

namespace {

// ============================================================================
// 1. Custom Test Progress & Pass/Fail Banner Printer
// ============================================================================
class SectionReporter {
 public:
  explicit SectionReporter(std::string sectionName)
      : m_section(std::move(sectionName)) {
    std::cout << "\n[TESTING ] " << m_section << std::endl;
  }

  ~SectionReporter() {
    const bool failed = ::testing::Test::HasFailure();
    std::cout << (failed ? "[FAILED  ] " : "[PASSED  ] ") << m_section
              << std::endl;
  }

 private:
  std::string m_section;
};

#define TEST_SECTION(description) \
  SCOPED_TRACE(description);      \
  SectionReporter _section_reporter_##__LINE__(description)
// ============================================================================
// 2. Lightweight In-Process Loopback Server for RealConnection / ServerClient
// ============================================================================
class LoopbackServer {
 public:
  using HandlerFn = std::function<nlohmann::json(const nlohmann::json&)>;
  // Return a non-empty string to send raw wire bytes; return "" to use
  // m_handler.
  using RawHandlerFn = std::function<std::string(const nlohmann::json&)>;

  explicit LoopbackServer(HandlerFn handler, RawHandlerFn rawHandler = nullptr)
      : m_handler(std::move(handler)), m_rawHandler(std::move(rawHandler)) {
    m_listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (m_listenFd < 0) {
      throw std::runtime_error("Failed to create test socket");
    }

    int opt = 1;
    ::setsockopt(m_listenFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;  // Let OS assign an ephemeral free port

    if (::bind(m_listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) <
        0) {
      ::close(m_listenFd);
      throw std::runtime_error("Failed to bind test socket");
    }

    socklen_t len = sizeof(addr);
    ::getsockname(m_listenFd, reinterpret_cast<sockaddr*>(&addr), &len);
    m_port = ntohs(addr.sin_port);

    if (::listen(m_listenFd, 4) < 0) {
      ::close(m_listenFd);
      throw std::runtime_error("Failed to listen on test socket");
    }

    m_thread = std::thread([this]() { serveLoop(); });
  }

  ~LoopbackServer() { stop(); }

  std::uint16_t port() const noexcept { return m_port; }

  std::vector<nlohmann::json> receivedRequests() const {
    std::lock_guard<std::mutex> lock(m_requestsMutex);
    return m_requests;
  }

  void stop() {
    if (!m_running.exchange(false)) {
      return;
    }
    ::shutdown(m_listenFd, SHUT_RDWR);
    ::close(m_listenFd);
    if (m_thread.joinable()) {
      m_thread.join();
    }
  }

 private:
  void serveLoop() {
    while (m_running.load()) {
      sockaddr_in clientAddr{};
      socklen_t clientLen = sizeof(clientAddr);
      int clientFd = ::accept(
          m_listenFd, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
      if (clientFd < 0) {
        break;
      }

      while (m_running.load()) {
        std::string rawMsg = readFrame(clientFd);
        if (rawMsg.empty()) {
          break;
        }

        nlohmann::json req = nlohmann::json::parse(rawMsg, nullptr, false);
        if (req.is_discarded()) {
          break;
        }
        {
          std::lock_guard<std::mutex> lock(m_requestsMutex);
          m_requests.push_back(req);
        }

        std::string wirePayload =
            m_rawHandler ? m_rawHandler(req) : std::string{};
        if (wirePayload.empty()) {
          wirePayload = m_handler(req).dump();
        }

        if (!writeFrame(clientFd, wirePayload)) {
          break;
        }
      }

      ::close(clientFd);
    }
  }

  // Matches Connection::Socket::sx() / rx() 4-byte network-order length prefix.
  static constexpr bool kUseLengthPrefix = true;

  static std::string readFrame(int fd) {
    if constexpr (kUseLengthPrefix) {
      std::uint32_t netLen = 0;
      ssize_t n = ::recv(fd, &netLen, sizeof(netLen), MSG_WAITALL);
      if (n != sizeof(netLen)) return {};
      std::uint32_t msgLen = ntohl(netLen);
      if (msgLen == 0 || msgLen > 10u * 1024u * 1024u) return {};
      std::string buf(msgLen, '\0');
      ssize_t got = ::recv(fd, buf.data(), msgLen, MSG_WAITALL);
      if (got != static_cast<ssize_t>(msgLen)) return {};
      return buf;
    } else {
      std::string buf(65536, '\0');
      ssize_t n = ::recv(fd, buf.data(), buf.size(), 0);
      if (n <= 0) return {};
      buf.resize(static_cast<std::size_t>(n));
      return buf;
    }
  }

  static bool writeFrame(int fd, const std::string& payload) {
    if constexpr (kUseLengthPrefix) {
      std::uint32_t netLen = htonl(static_cast<std::uint32_t>(payload.size()));
      std::string packet;
      packet.resize(sizeof(netLen) + payload.size());
      std::memcpy(packet.data(), &netLen, sizeof(netLen));
      std::memcpy(packet.data() + sizeof(netLen), payload.data(),
                  payload.size());
      ssize_t sent = ::send(fd, packet.data(), packet.size(), 0);
      return sent == static_cast<ssize_t>(packet.size());
    } else {
      ssize_t sent = ::send(fd, payload.data(), payload.size(), 0);
      return sent == static_cast<ssize_t>(payload.size());
    }
  }

  int m_listenFd{-1};
  std::uint16_t m_port{0};
  std::atomic<bool> m_running{true};
  std::thread m_thread;
  HandlerFn m_handler;
  RawHandlerFn m_rawHandler;
  mutable std::mutex m_requestsMutex;
  std::vector<nlohmann::json> m_requests;
};
// ============================================================================
// 3. Test Fixture & Sample Data Builders
// ============================================================================
class TeacherCliTest : public ::testing::Test {
 protected:
  static constexpr const char* kTeacherId = "T-1001";
  static constexpr const char* kTeacherName = "Jane Smith";
  static constexpr const char* kPassword = "SecretPassword123!";
  static constexpr const char* kSalt = "random_salt_xyz";

  static nlohmann::json makeOk(const std::string& action,
                               nlohmann::json result) {
    return nlohmann::json{{"status", "ok"},
                          {"data", "teacher"},
                          {"action", action},
                          {"result", std::move(result)}};
  }

  static nlohmann::json makeErr(const std::string& action,
                                const std::string& msg) {
    return nlohmann::json{{"status", "error"},
                          {"data", "teacher"},
                          {"action", action},
                          {"message", msg}};
  }

  static AA::Teacher makeSampleTeacher() {
    AA::School school;
    school.setName("Oakdale High");
    // Matches Teacher(lName, fName, teacherID, emailAddr, school)
    return AA::Teacher("Smith", "Jane", kTeacherId, "smith@oakdale.edu",
                       school);
  }

  static std::vector<AA::Student> makeSampleRoster() {
    AA::School school;
    school.setName("Oakdale High");

    AA::Student s1("S-01", "alice@oakdale.edu", "Adams", "Alice", 1, school);
    s1.addTest("TST-1", "Algebra Midterm", 92.0f,
               DT::Date{"2026-10-15 12:00:00"});
    s1.addTest("TST-2", "Geometry Quiz", 88.0f,
               DT::Date{"2026-11-02 12:00:00"});

    AA::Student s2("S-02", "bob@oakdale.edu", "Brown", "Bob", 2, school);
    s2.addTest("TST-1", "Algebra Midterm", 76.0f,
               DT::Date{"2026-10-15 12:00:00"});

    return {s1, s2};
  }

  static AA::Test makeSampleTest(const std::string& id = "TST-1",
                                 const std::string& name = "Algebra Midterm") {
    AA::Test t(name, makeSampleTeacher(), id, 10);
    t.setSubject("Mathematics");
    t.setDescription("Covers linear equations and inequalities");
    AA::TestVec qs;
    AA::QandA q1("Solve 2x + 4 = 10", "x = 3");
    q1.setTestID(id);
    qs.push_back(q1);
    t.setTest(qs);
    return t;
  }

  static AA::OpenTest makeSampleOpenTest(
      int openId = 42, const std::string& testId = "TST-1",
      const std::string& testName = "Algebra Midterm",
      const std::string& subject = "Mathematics") {
    AA::OpenTest ot;
    ot.setID(openId);
    ot.setTestID(testId);
    ot.setTeacherName(kTeacherName);
    ot.setDueDate(DT::Date{"2026-12-20 23:59:59"});
    ot.setDuration(45);
    ot.setStatus("Open");
    ot.setSubject(subject);
    ot.setTestName(testName);
    return ot;
  }

  LoopbackServer::HandlerFn defaultHandler() {
    return [this](const nlohmann::json& req) -> nlohmann::json {
      const std::string data = req.value("data", "");
      const std::string action = req.value("action", "");
      const auto& payload = req.value("payload", nlohmann::json::object());

      if (data == "teacher" && action == "get_credentials") {
        if (payload.value("teacher_id", "") != kTeacherId) {
          return makeErr(action, "Teacher ID not found");
        }
        const std::string hashed = Hash::toHex(
            Hash::Hash{}(std::string{kPassword} + std::string{kSalt}));
        return makeOk(action, {{"teacher_id", kTeacherId},
                               {"salt", kSalt},
                               {"password", hashed}});
      }

      if (data == "teacher" && action == "get") {
        return makeOk(action, {{"teacher", makeSampleTeacher()}});
      }

      if (data == "teacher" &&
          (action == "get_roster" || action == "get_roster_for_period")) {
        auto roster = makeSampleRoster();
        if (action == "get_roster_for_period") {
          const unsigned int period = payload.value("class_period", 0u);
          std::erase_if(roster, [period](const AA::Student& s) {
            return s.getClassPeriod() != period;
          });
          return makeOk(action, {{"teacher_id", kTeacherId},
                                 {"class_period", period},
                                 {"roster", roster}});
        }
        return makeOk(action, {{"teacher_id", kTeacherId}, {"roster", roster}});
      }

      if (data == "teacher" && action == "update_grade") {
        m_lastUpdatedGrade = payload;
        return makeOk(action, payload);
      }

      if (data == "teacher" && action == "get_tests") {
        return makeOk(action,
                      {{"teacher_id", kTeacherId},
                       {"tests", std::vector<AA::Test>{makeSampleTest()}},
                       {"page", 1},
                       {"page_size", 5},
                       {"total_tests", 1},
                       {"total_pages", 1}});
      }

      if (data == "teacher" && action == "get_open_tests") {
        return makeOk(
            action,
            {{"teacher_id", kTeacherId},
             {"open_tests", std::vector<AA::OpenTest>{makeSampleOpenTest()}},
             {"page", 1},
             {"page_size", 5},
             {"total_tests", 1},
             {"total_pages", 1}});
      }

      if (data == "teacher" && action == "close_open_test") {
        return makeOk(action,
                      {{"open_test_id", payload.value("open_test_id", 0)},
                       {"deleted", true}});
      }

      if (data == "teacher" && (action == "assign_open_test" ||
                                action == "assign_open_test_multiple")) {
        m_lastAssignment = payload;
        return makeOk(action, payload);
      }

      if (data == "test" && action == "load_paginated") {
        return makeOk(action, {{"tests", std::vector<AA::Test>{makeSampleTest(
                                             "TST-99", "World History")}},
                               {"page", 1},
                               {"page_size", 5},
                               {"total_tests", 1},
                               {"total_pages", 1}});
      }

      if (data == "test" && action == "save_with_questions") {
        m_lastCreatedTest = payload;
        return makeOk(action, {{"saved", true}});
      }

      if (data == "test" && action == "save_open_test") {
        return makeOk(action, {{"open_test_id", 77}});
      }

      if (data == "test" && action == "update_with_questions") {
        m_lastEditedTest = payload;
        return makeOk(action, {{"updated", true}});
      }

      if (data == "test" && action == "delete") {
        return makeOk(action, {{"deleted", true}});
      }

      return makeErr(action, "Unhandled test action: " + action);
    };
  }

  std::string runCliSession(const LoopbackServer& server,
                            const std::string& input) {
    std::ostringstream out;
    try {
      AA::Client::ServerClient client("127.0.0.1", server.port());
      std::istringstream in(input);
      AA::Cli::TeacherCli cli(client, in, out);
      cli.run();
    } catch (const std::exception& ex) {
      out << "\n[UNCAUGHT EXCEPTION] " << ex.what() << "\n";
    } catch (...) {
      out << "\n[UNCAUGHT EXCEPTION] Unknown non-std::exception\n";
    }
    return out.str();
  }

  static std::string loginPrefix() {
    return std::format("1\n{}\n{}\n\n", kTeacherId, kPassword);
  }

  nlohmann::json m_lastUpdatedGrade;
  nlohmann::json m_lastAssignment;
  nlohmann::json m_lastCreatedTest;
  nlohmann::json m_lastEditedTest;
};
// ============================================================================
// 4. Test Cases
// ============================================================================

TEST_F(TeacherCliTest, ExitsImmediatelyWhenServerUnreachable) {
  TEST_SECTION("Connection Guard: Fails gracefully when server is offline");

  EXPECT_THROW(
      {
        AA::Client::ServerClient client("127.0.0.1", 1);
        std::istringstream in("11\n");
        std::ostringstream out;
        AA::Cli::TeacherCli cli(client, in, out);
        cli.run();
      },
      Connection::NetworkError);
}

TEST_F(TeacherCliTest, BlocksProtectedMenuActionsBeforeLogin) {
  TEST_SECTION("Auth Guard: Rejects Roster/Gradebook/Tests when not logged in");

  LoopbackServer server(defaultHandler());
  const std::string output = runCliSession(server,
                                           "2\n\n"   // Roster
                                           "3\n\n"   // Gradebook
                                           "4\n\n"   // Your Tests
                                           "10\n\n"  // Logout
                                           "11\n");  // Exit

  EXPECT_NE(output.find("Log in required!"), std::string::npos) << output;
  EXPECT_TRUE(server.receivedRequests().empty());
}

TEST_F(TeacherCliTest, LoginSuccessDuplicateLoginAndLogout) {
  TEST_SECTION(
      "Authentication: Valid login, duplicate login guard, and logout");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "1\n\n"   // Duplicate login attempt
                             "10\n\n"  // Logout
                             "11\n";   // Exit

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Log in successful"), std::string::npos) << output;
  EXPECT_NE(output.find("You are already logged in"), std::string::npos)
      << output;
  EXPECT_NE(output.find("You have been logged out."), std::string::npos)
      << output;
}

TEST_F(TeacherCliTest, LoginRejectsWrongPassword) {
  TEST_SECTION("Authentication: Rejects invalid password without crashing");

  LoopbackServer server(defaultHandler());
  const std::string script =
      std::format("1\n{}\nWrongPassword!\n\n11\n", kTeacherId);

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Invalid username or password"), std::string::npos)
      << output;
  EXPECT_EQ(output.find("Log in successful"), std::string::npos) << output;
}

TEST_F(TeacherCliTest, ViewRosterAllPeriodsAndSinglePeriod) {
  TEST_SECTION("Roster Display: All periods (0) and specific class period (1)");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "2\n0\n\n"   // All periods
                             "2\n1\n\n"   // Period 1 only
                             "2\n99\n\n"  // Out-of-range period (>10)
                             "11\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Adams Alice"), std::string::npos) << output;
  EXPECT_NE(output.find("Brown Bob"), std::string::npos) << output;
  EXPECT_NE(output.find("Invalid: must be an integer from 0 to 10."),
            std::string::npos)
      << output;
}

TEST_F(TeacherCliTest, GradebookViewReportAndUpdateGrade) {
  TEST_SECTION(
      "Gradebook & Integrated Edit: Inspect report and update student grade");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "3\n"     // Menu 3: Gradebook
                             "0\n"     // All class periods
                             "1\n1\n"  // View detailed report -> Test #1
                             "2\n"     // Update a student's grade
                             "1\n"     // Student #1 (Adams Alice)
                             "1\n"     // Test #1 (Algebra Midterm [TST-1])
                             "98.5\n"  // New grade = 98.5
                             "0\n"     // Back to main menu
                             "\n"      // Pause for Enter
                             "11\n";   // Exit

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("=== Report: Algebra Midterm ==="), std::string::npos)
      << output;
  EXPECT_NE(
      output.find("Updated Adams Alice's grade on 'Algebra Midterm' to 98.5."),
      std::string::npos)
      << output;
  EXPECT_NE(output.find("98.5"), std::string::npos) << output;

  ASSERT_FALSE(m_lastUpdatedGrade.is_null());
  EXPECT_EQ(m_lastUpdatedGrade.value("teacher_id", ""), kTeacherId);
  EXPECT_EQ(m_lastUpdatedGrade.value("student_id", ""), "S-01");
  EXPECT_EQ(m_lastUpdatedGrade.value("test_id", ""), "TST-1");
  EXPECT_FLOAT_EQ(m_lastUpdatedGrade.value("grade", 0.0f), 98.5f);
}

TEST_F(TeacherCliTest, GradebookRejectsOutOfBoundsGrade) {
  TEST_SECTION("Gradebook Validation: Rejects grades < 0 or > 100");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "3\n0\n"
                             "2\n1\n1\n105.0\n"  // > 100 -> rejected
                             "2\n1\n1\n-5\n"     // < 0 -> rejected
                             "0\n\n"
                             "11\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Invalid grade: must be between 0 and 100."),
            std::string::npos)
      << output;
  EXPECT_TRUE(m_lastUpdatedGrade.is_null());
}

TEST_F(TeacherCliTest, ManageTeacherTestsEditAndDelete) {
  TEST_SECTION("Your Tests: Paginated selection, edit test, and delete test");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "4\n"                // Menu 4: Your Tests
                             "1\n"                // Select Test #1
                             "2\n"                // Edit test
                             "1\nUpdated Name\n"  // Edit field 1: Name
                             "s\n"                // Save changes
                             "1\n"                // Select Test #1 again
                             "3\n"                // Delete test
                             "y\n"                // Confirm delete
                             "q\n"                // Quit paginated menu
                             "11\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Test \"Updated Name\" updated successfully."),
            std::string::npos)
      << output;
  EXPECT_NE(output.find("has been deleted."), std::string::npos) << output;
  ASSERT_FALSE(m_lastEditedTest.is_null());
  EXPECT_EQ(m_lastEditedTest.value("teacher_id", ""), kTeacherId);
}

TEST_F(TeacherCliTest, OpenTestsAssignMultipleStudentsAndCloseEarly) {
  TEST_SECTION(
      "Your Open Tests: Assign multiple students and close test early");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "5\n"    // Menu 5: Your Open Tests
                             "1\n"    // Select Open Test #1
                             "2\n"    // Add multiple students
                             "0\n"    // All periods
                             "1-2\n"  // Range selection: students 1 and 2
                             "1\n"    // Select Open Test #1 again
                             "3\n"    // Close test early
                             "y\n"    // Confirm close
                             "q\n"    // Quit paginated menu
                             "11\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Successfully assigned 2 student(s) to Open Test 42."),
            std::string::npos)
      << output;
  EXPECT_NE(output.find("Open Test #42 has been closed."), std::string::npos)
      << output;
  ASSERT_TRUE(m_lastAssignment.contains("student_ids"));
  EXPECT_EQ(m_lastAssignment["student_ids"].size(), 2u);
}

TEST_F(TeacherCliTest, CreateTestAndOpenImmediately) {
  TEST_SECTION("Create Test: Multi-question creation and immediate class open");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "7\n"                    // Menu 7: Create Test
                             "Physics Quiz 1\n"       // Test Name
                             "6\n"                    // Subject #6: Physics
                             "Kinematics basics\n"    // Description
                             "11\n"                   // Grade Level
                             "What is F = ma?\n"      // Q1
                             "Newton's Second Law\n"  // A1
                             "y\n"                    // Add another question
                             "Unit of force?\n"       // Q2
                             "Newton\n"               // A2
                             "n\n"                    // Done adding questions
                             "y\n"  // Open test for class now?
                             "2026-12-30 23:59:59\n"  // Due Date
                             "30\n"                   // Duration
                             "0\n"                    // Skip assigning students
                             "\n"                     // Pause for Enter
                             "11\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Test 'Physics Quiz 1'"), std::string::npos) << output;
  EXPECT_NE(output.find("opened for your class!"), std::string::npos) << output;
  ASSERT_TRUE(m_lastCreatedTest.contains("test"));
}
TEST_F(TeacherCliTest,
       VerifiesWireProtocolRequestsForLoginRosterAndGradeUpdate) {
  TEST_SECTION("Wire Protocol: Verifies JSON data, action, and payload fields");

  LoopbackServer server(defaultHandler());
  const std::string script =
      loginPrefix() +
      "2\n1\n\n"         // Roster for period 1
      "3\n0\n"           // Gradebook -> All periods
      "2\n1\n1\n98.5\n"  // Update student #1 test #1 to 98.5
      "0\n\n"            // Return to main menu
      "11\n";            // Exit

  const std::string output = runCliSession(server, script);
  ASSERT_NE(output.find("Log in successful"), std::string::npos) << output;

  const auto reqs = server.receivedRequests();
  ASSERT_GE(reqs.size(), 4u);

  EXPECT_EQ(reqs[0].value("data", ""), "teacher");
  EXPECT_EQ(reqs[0].value("action", ""), "get_credentials");
  ASSERT_TRUE(reqs[0].contains("payload"));
  EXPECT_EQ(reqs[0]["payload"].value("teacher_id", ""), kTeacherId);

  EXPECT_EQ(reqs[1].value("data", ""), "teacher");
  EXPECT_EQ(reqs[1].value("action", ""), "get");
  ASSERT_TRUE(reqs[1].contains("payload"));
  EXPECT_EQ(reqs[1]["payload"].value("teacher_id", ""), kTeacherId);

  EXPECT_EQ(reqs[2].value("data", ""), "teacher");
  EXPECT_EQ(reqs[2].value("action", ""), "get_roster_for_period");
  ASSERT_TRUE(reqs[2].contains("payload"));
  EXPECT_EQ(reqs[2]["payload"].value("teacher_id", ""), kTeacherId);
  EXPECT_EQ(reqs[2]["payload"].value("class_period", 0u), 1u);

  auto gradeIt =
      std::find_if(reqs.begin(), reqs.end(), [](const nlohmann::json& r) {
        return r.value("action", "") == "update_grade";
      });
  ASSERT_NE(gradeIt, reqs.end());
  EXPECT_EQ(gradeIt->value("data", ""), "teacher");
  ASSERT_TRUE(gradeIt->contains("payload"));
  EXPECT_EQ((*gradeIt)["payload"].value("teacher_id", ""), kTeacherId);
  EXPECT_EQ((*gradeIt)["payload"].value("student_id", ""), "S-01");
  EXPECT_EQ((*gradeIt)["payload"].value("test_id", ""), "TST-1");
  EXPECT_FLOAT_EQ((*gradeIt)["payload"].value("grade", 0.0f), 98.5f);
}

TEST_F(TeacherCliTest, VerifiesWireProtocolPayloadsForCreateOpenAndDeleteTest) {
  TEST_SECTION(
      "Wire Protocol: Verifies save_with_questions, save_open_test, and delete "
      "payloads");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "7\n"                    // Menu 7: Create Test
                             "Physics Quiz 1\n"       // Test Name
                             "6\n"                    // Subject #6: Physics
                             "Kinematics basics\n"    // Description
                             "11\n"                   // Grade Level
                             "What is F = ma?\n"      // Q1
                             "Newton's Second Law\n"  // A1
                             "n\n"                    // Done adding questions
                             "y\n"  // Open test for class now? -> yes
                             "2026-12-30 23:59:59\n"  // Due Date
                             "30\n"                   // Duration
                             "0\n"                    // Skip assigning students
                             "\n"                     // Pause for Enter
                             "4\n"                    // Menu 4: Your Tests
                             "1\n"                    // Select Test #1
                             "3\n"                    // Delete test
                             "y\n"                    // Confirm delete
                             "q\n"                    // Quit paginated menu
                             "11\n";                  // Exit

  const std::string output = runCliSession(server, script);
  ASSERT_NE(output.find("Log in successful"), std::string::npos) << output;

  const auto reqs = server.receivedRequests();
  const auto findByAction = [&reqs](const std::string& actionName) {
    return std::find_if(reqs.begin(), reqs.end(),
                        [&actionName](const nlohmann::json& r) {
                          return r.value("action", "") == actionName;
                        });
  };

  const auto saveTestIt = findByAction("save_with_questions");
  ASSERT_NE(saveTestIt, reqs.end());
  EXPECT_EQ(saveTestIt->value("data", ""), "test");
  ASSERT_TRUE(saveTestIt->contains("payload"));
  const auto& savePayload = (*saveTestIt)["payload"];
  ASSERT_TRUE(savePayload.contains("test"));
  EXPECT_EQ(savePayload["test"].value("name", ""), "Physics Quiz 1");
  EXPECT_EQ(savePayload["test"].value("subject", ""), "Physics");
  EXPECT_EQ(savePayload["test"].value("level", 0), 11);
  ASSERT_TRUE(savePayload["test"].contains("test"));
  ASSERT_TRUE(savePayload["test"]["test"].is_array());
  EXPECT_EQ(savePayload["test"]["test"].size(), 1u);

  const auto openTestIt = findByAction("save_open_test");
  ASSERT_NE(openTestIt, reqs.end());
  EXPECT_EQ(openTestIt->value("data", ""), "test");
  ASSERT_TRUE(openTestIt->contains("payload"));
  const auto& openPayload = (*openTestIt)["payload"];
  ASSERT_TRUE(openPayload.contains("open_test"));
  EXPECT_EQ(openPayload["open_test"].value("teacherName", ""), "J. Smith");
  EXPECT_EQ(openPayload["open_test"].value("duration", 0), 30);

  const auto deleteIt = findByAction("delete");
  ASSERT_NE(deleteIt, reqs.end());
  EXPECT_EQ(deleteIt->value("data", ""), "test");
  ASSERT_TRUE(deleteIt->contains("payload"));
  const auto& deletePayload = (*deleteIt)["payload"];
  EXPECT_EQ(deletePayload.value("teacher_id", ""), kTeacherId);
  EXPECT_EQ(deletePayload.value("test_id", ""), "TST-1");
}

TEST_F(TeacherCliTest, VerifiesWireProtocolPayloadsForAssignAndCloseOpenTest) {
  TEST_SECTION(
      "Wire Protocol: Verifies assign_open_test_multiple and close_open_test "
      "payloads");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "5\n"    // Menu 5: Your Open Tests
                             "1\n"    // Select Open Test #1
                             "2\n"    // Add multiple students
                             "0\n"    // All periods
                             "1-2\n"  // Range selection: students 1 and 2
                             "1\n"    // Select Open Test #1 again
                             "3\n"    // Close test early
                             "y\n"    // Confirm close
                             "q\n"    // Quit paginated menu
                             "11\n";  // Exit

  const std::string output = runCliSession(server, script);
  ASSERT_NE(output.find("Log in successful"), std::string::npos) << output;

  const auto reqs = server.receivedRequests();
  const auto findByAction = [&reqs](const std::string& actionName) {
    return std::find_if(reqs.begin(), reqs.end(),
                        [&actionName](const nlohmann::json& r) {
                          return r.value("action", "") == actionName;
                        });
  };

  auto assignIt = findByAction("assign_open_test_multiple");
  if (assignIt == reqs.end()) {
    assignIt = findByAction("assign_open_test");
  }
  ASSERT_NE(assignIt, reqs.end());
  EXPECT_EQ(assignIt->value("data", ""), "teacher");
  ASSERT_TRUE(assignIt->contains("payload"));
  const auto& assignPayload = (*assignIt)["payload"];
  EXPECT_EQ(assignPayload.value("teacher_id", ""), kTeacherId);
  EXPECT_EQ(assignPayload.value("open_test_id", 0), 42);
  ASSERT_TRUE(assignPayload.contains("student_ids"));
  ASSERT_TRUE(assignPayload["student_ids"].is_array());
  EXPECT_EQ(assignPayload["student_ids"].size(), 2u);

  const auto closeIt = findByAction("close_open_test");
  ASSERT_NE(closeIt, reqs.end());
  EXPECT_EQ(closeIt->value("data", ""), "teacher");
  ASSERT_TRUE(closeIt->contains("payload"));
  const auto& closePayload = (*closeIt)["payload"];
  EXPECT_EQ(closePayload.value("teacher_id", ""), kTeacherId);
  EXPECT_EQ(closePayload.value("open_test_id", 0), 42);
}

TEST_F(TeacherCliTest, HandlesServerErrorResponsesGracefully) {
  TEST_SECTION(
      "Error Handling: Survives server error responses without crashing");

  LoopbackServer server([](const nlohmann::json& req) -> nlohmann::json {
    const std::string data = req.value("data", "");
    const std::string action = req.value("action", "");
    const auto& payload = req.value("payload", nlohmann::json::object());

    if (data == "teacher" && action == "get_credentials") {
      if (payload.value("teacher_id", "") != kTeacherId) {
        return makeErr(action, "Teacher ID not found");
      }
      const std::string hashed = Hash::toHex(
          Hash::Hash{}(std::string{kPassword} + std::string{kSalt}));
      return makeOk(
          action,
          {{"teacher_id", kTeacherId}, {"salt", kSalt}, {"password", hashed}});
    }

    if (data == "teacher" && action == "get") {
      return makeOk(action, {{"teacher", makeSampleTeacher()}});
    }

    if (action == "get_roster" || action == "get_roster_for_period") {
      return makeErr(action, "Simulated database failure loading roster");
    }

    if (action == "update_grade") {
      return makeErr(action, "Simulated grade persistence failure");
    }

    if (action == "close_open_test") {
      return makeErr(action, "Simulated error closing open test");
    }

    return makeErr(action, "Simulated server error for action: " + action);
  });

  const std::string script =
      loginPrefix() +
      "2\n0\n\n"  // Roster -> server error
      "3\n0\n\n"  // Gradebook -> roster error returns to menu
      "11\n";     // Clean exit

  const std::string output = runCliSession(server, script);

  ASSERT_NE(output.find("Log in successful"), std::string::npos) << output;
  EXPECT_NE(output.find("Error: Simulated database failure loading roster"),
            std::string::npos)
      << output;
  EXPECT_TRUE(m_lastUpdatedGrade.is_null());
  EXPECT_FALSE(server.receivedRequests().empty());
}

TEST_F(TeacherCliTest, HandlesMalformedAndTruncatedJsonResponsesGracefully) {
  TEST_SECTION(
      "Error Handling: Survives malformed and truncated JSON without crashing");
  int rosterCalls = 0;
  LoopbackServer server(
      [](const nlohmann::json& req) -> nlohmann::json {
        const std::string data = req.value("data", "");
        const std::string action = req.value("action", "");
        const auto& payload = req.value("payload", nlohmann::json::object());
        if (data == "teacher" && action == "get_credentials") {
          if (payload.value("teacher_id", "") != kTeacherId) {
            return makeErr(action, "Teacher ID not found");
          }
          const std::string hashed = Hash::toHex(
              Hash::Hash{}(std::string{kPassword} + std::string{kSalt}));
          return makeOk(action, {{"teacher_id", kTeacherId},
                                 {"salt", kSalt},
                                 {"password", hashed}});
        }
        if (data == "teacher" && action == "get") {
          return makeOk(action, {{"teacher", makeSampleTeacher()}});
        }
        return makeErr(action, "Fallback");
      },
      [&rosterCalls](const nlohmann::json& req) -> std::string {
        const std::string data = req.value("data", "");
        const std::string action = req.value("action", "");
        if (data == "teacher" &&
            (action == "get_credentials" || action == "get")) {
          return {};
        }
        if (action == "get_roster" || action == "get_roster_for_period") {
          ++rosterCalls;
          if (rosterCalls == 1) {
            return R"({"status":"ok","data":"teacher","result":{"roster":[)";
          }
          return "not-valid-json{{{";
        }
        return R"({"status":"ok","action":)";
      });
  const std::string script = loginPrefix() +
                             "2\n0\n\n"  // Roster -> malformed JSON
                             "2\n1\n\n"  // Roster -> invalid/garbage JSON
                             "11\n";     // Clean exit
  const std::string output = runCliSession(server, script);
  ASSERT_NE(output.find("Log in successful"), std::string::npos) << output;
  EXPECT_GE(rosterCalls, 2);
  EXPECT_FALSE(server.receivedRequests().empty());
}
}  // namespace
