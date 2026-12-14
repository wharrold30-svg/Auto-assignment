#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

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
#include "GradeRecord.h"
#include "Hash.h"
#include "OpenTest.h"
#include "School.h"
#include "ServerClient.h"
#include "Student.h"
#include "StudentCLI.h"
#include "Teacher.h"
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
class StudentCliTest : public ::testing::Test {
 protected:
  static constexpr const char* kStudentId = "S-1001";
  static constexpr const char* kPassword = "SecretPassword123!";
  static constexpr const char* kSalt = "random_salt_xyz";

  nlohmann::json m_lastReturnedTest;

  static nlohmann::json makeOk(const std::string& data,
                               const std::string& action,
                               nlohmann::json result) {
    return nlohmann::json{{"status", "ok"},
                          {"data", data},
                          {"action", action},
                          {"result", std::move(result)}};
  }

  static nlohmann::json makeErr(const std::string& data,
                                const std::string& action,
                                const std::string& msg) {
    return nlohmann::json{{"status", "error"},
                          {"data", data},
                          {"action", action},
                          {"message", msg}};
  }

  static AA::Student makeSampleStudent() {
    AA::School school;
    school.setName("Oakdale High");
    return AA::Student(kStudentId, "alex@oakdale.edu", "Rivera", "Alex", 1,
                       school);
  }

  static AA::Teacher makeSampleTeacher(const std::string& id = "T-1001",
                                       const std::string& last = "Smith",
                                       const std::string& first = "Jane") {
    AA::School school;
    school.setName("Oakdale High");
    return AA::Teacher(last, first, id, "smith@oakdale.edu", school);
  }

  static AA::OpenTest makeSampleOpenTest(
      int openId = 55, const std::string& testId = "TST-1",
      const std::string& subject = "Math",
      const std::string& name = "Algebra Midterm",
      const std::string& teacherName = "Ms. Smith",
      const std::string& status = "Pending") {
    AA::OpenTest ot(openId, testId, "T-1001", DT::Date{"2026-12-01 00:00:00"},
                    DT::Date{"2026-12-20 23:59:59"}, 0, status);
    ot.setSubject(subject);
    ot.setTestName(name);
    ot.setTeacherName(teacherName);
    return ot;
  }

  static AA::Test makeSampleTest(const std::string& id = "TST-1",
                                 const std::string& name = "Algebra Midterm") {
    AA::Test t(name, makeSampleTeacher(), id, 10);
    t.setSubject("Math");
    t.setDescription("Basic linear equations");

    AA::TestVec qs;
    AA::QandA q1("2 + 2 = ?", "4");
    q1.setTestID(id);
    AA::QandA q2("3 * 3 = ?", "9");
    q2.setTestID(id);
    qs.push_back(q1);
    qs.push_back(q2);
    t.setTest(qs);
    return t;
  }

  LoopbackServer::HandlerFn defaultHandler() {
    return [this](const nlohmann::json& req) -> nlohmann::json {
      const std::string data = req.value("data", "");
      const std::string action = req.value("action", "");
      const auto& payload = req.value("payload", nlohmann::json::object());

      if (data == "student" && action == "get_credentials") {
        if (payload.value("student_id", "") != kStudentId) {
          return makeErr(data, action, "Student ID not found");
        }
        const std::string hashed = Hash::toHex(
            Hash::Hash{}(std::string{kPassword} + std::string{kSalt}));
        return makeOk(data, action,
                      {{"student_id", kStudentId},
                       {"salt", kSalt},
                       {"password", hashed}});
      }

      if (data == "student" && action == "get") {
        return makeOk(data, action, {{"student", makeSampleStudent()}});
      }

      if (data == "student" && action == "load_schedule") {
        return makeOk(data, action,
                      {{"student_id", kStudentId},
                       {"schedule", nlohmann::json::array({
                                        {{"teacher_id", "T-1002"},
                                         {"class_period", 3},
                                         {"subject", "History"}},
                                        {{"teacher_id", "T-1001"},
                                         {"class_period", 1},
                                         {"subject", "Algebra"}},
                                    })}});
      }

      if (data == "teacher" && action == "get") {
        const std::string tid = payload.value("teacher_id", "");
        const auto teacher =
            (tid == "T-1001") ? makeSampleTeacher("T-1001", "Smith", "Jane")
                              : makeSampleTeacher("T-1002", "Miller", "David");
        return makeOk(data, action, {{"teacher", teacher}});
      }

      if (data == "student" && action == "get_assignments") {
        std::vector<AA::GradeRecord> records = {
            AA::GradeRecord(kStudentId, "T-1", 101, "Quiz 1", "Math",
                            DT::Date{"2026-12-01 00:00:00"},
                            DT::Date{"2026-12-01 12:00:00"}, 90.0f,
                            "Submitted"),
            AA::GradeRecord(kStudentId, "T-2", 102, "Quiz 2", "Math",
                            DT::Date{"2026-12-05 00:00:00"},
                            DT::Date{"2026-12-05 12:00:00"}, 80.0f,
                            "Submitted"),
            AA::GradeRecord(kStudentId, "T-3", 103, "Lab 1", "Science",
                            DT::Date{"2026-12-10 00:00:00"}, DT::Date{}, 0.0f,
                            "Pending"),
        };
        return makeOk(data, action,
                      {{"student_id", kStudentId}, {"assignments", records}});
      }

      if (data == "student" && action == "load_open_tests") {
        std::vector<AA::OpenTest> openTests = {
            makeSampleOpenTest(55, "TST-1", "Math", "Algebra Midterm",
                               "Ms. Smith", "Pending"),
            makeSampleOpenTest(56, "TST-2", "Science", "Biology Quiz",
                               "Mr. Miller", "Submitted"),
        };
        return makeOk(data, action,
                      {{"student_id", kStudentId}, {"open_tests", openTests}});
      }

      if (data == "test" && action == "load_with_questions") {
        return makeOk(data, action, {{"test", makeSampleTest()}});
      }

      if (data == "student" && action == "return_test") {
        m_lastReturnedTest = payload;
        return makeOk(data, action,
                      {{"student_id", kStudentId},
                       {"open_test_id", payload.value("open_test_id", 0)},
                       {"status", "Submitted"},
                       {"grade", payload.value("grade", 0.0f)}});
      }

      return makeErr(data, action, "Unhandled student test action: " + action);
    };
  }

  std::string runCliSession(const LoopbackServer& server,
                            const std::string& input) {
    std::ostringstream out;
    try {
      AA::Client::ServerClient client("127.0.0.1", server.port());
      std::istringstream in(input);
      AA::Cli::StudentCli cli(client, in, out);
      cli.run();
    } catch (const std::exception& ex) {
      out << "\n[UNCAUGHT EXCEPTION] " << ex.what() << "\n";
    } catch (...) {
      out << "\n[UNCAUGHT EXCEPTION] Unknown non-std::exception\n";
    }
    return out.str();
  }

  static std::string loginPrefix() {
    return std::format("1\n{}\n{}\n\n", kStudentId, kPassword);
  }
};
// ============================================================================
// 4. Test Cases
// ============================================================================

TEST_F(StudentCliTest, ExitsImmediatelyWhenServerUnreachable) {
  TEST_SECTION("Connection Guard: Fails gracefully when server is offline");

  EXPECT_THROW(
      {
        AA::Client::ServerClient client("127.0.0.1", 1);
        std::istringstream in("6\n");
        std::ostringstream out;
        AA::Cli::StudentCli cli(client, in, out);
        cli.run();
      },
      Connection::NetworkError);
}

TEST_F(StudentCliTest, BlocksProtectedMenuActionsBeforeLogin) {
  TEST_SECTION(
      "Auth Guard: Rejects Open Tests/Schedule/Grades/Logout before login");

  LoopbackServer server(defaultHandler());
  const std::string output = runCliSession(server,
                                           "2\n\n"  // View / Take Open Test
                                           "3\n\n"  // View Class Schedule
                                           "4\n\n"  // View Grades
                                           "5\n\n"  // Logout
                                           "6\n");  // Exit

  EXPECT_NE(output.find("Log in required!"), std::string::npos) << output;
  EXPECT_TRUE(server.receivedRequests().empty());
}

TEST_F(StudentCliTest, HandlesUnknownMenuOptionGracefully) {
  TEST_SECTION("Menu Validation: Reports unknown option without crashing");

  LoopbackServer server(defaultHandler());
  const std::string output = runCliSession(server, "99\n\n6\n");

  EXPECT_NE(output.find("Unknown option."), std::string::npos) << output;
  EXPECT_TRUE(server.receivedRequests().empty());
}

TEST_F(StudentCliTest, RejectsEmptyCredentialsWithoutCallingServer) {
  TEST_SECTION("Authentication: Rejects blank Student ID / password locally");

  LoopbackServer server(defaultHandler());
  const std::string output = runCliSession(server, "1\n\n\n\n6\n");

  EXPECT_NE(output.find("Empty student ID or password"), std::string::npos)
      << output;
  EXPECT_TRUE(server.receivedRequests().empty());
}

TEST_F(StudentCliTest, LoginSuccessDuplicateLoginAndLogout) {
  TEST_SECTION(
      "Authentication: Valid login, duplicate login guard, and logout");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "1\n\n"  // Duplicate login attempt
                             "5\n\n"  // Logout
                             "6\n";   // Exit

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Log in successful"), std::string::npos) << output;
  EXPECT_NE(output.find("You are already logged in"), std::string::npos)
      << output;
  EXPECT_NE(output.find("Logged out"), std::string::npos) << output;
}

TEST_F(StudentCliTest, LoginRejectsWrongPassword) {
  TEST_SECTION("Authentication: Rejects invalid password without crashing");

  LoopbackServer server(defaultHandler());
  const std::string script =
      std::format("1\n{}\nWrongPassword!\n\n6\n", kStudentId);

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Invalid student ID or password"), std::string::npos)
      << output;
  EXPECT_EQ(output.find("Log in successful"), std::string::npos) << output;
}

TEST_F(StudentCliTest, DisplaysSortedScheduleWithSubjectAndTeacher) {
  TEST_SECTION(
      "Class Schedule: Displays Period, Subject, and Teacher sorted by period");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "3\n\n"  // View Class Schedule
                             "6\n";

  const std::string output = runCliSession(server, script);

  const auto posAlgebra = output.find("Algebra");
  const auto posHistory = output.find("History");
  ASSERT_NE(posAlgebra, std::string::npos) << output;
  ASSERT_NE(posHistory, std::string::npos) << output;
  EXPECT_LT(posAlgebra, posHistory);
}

TEST_F(StudentCliTest, DisplaysGradesWithPerSubjectAndOverallAverages) {
  TEST_SECTION(
      "Grades: Computes per-subject and overall averages excluding Pending");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "4\n\n"  // View Grades
                             "6\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Math Average: 85.00% (2 graded)"), std::string::npos)
      << output;
  EXPECT_NE(output.find("Science Average: -- (no graded items)"),
            std::string::npos)
      << output;
  EXPECT_NE(output.find("Overall Grade Average: 85.00% (2 of 3 graded)"),
            std::string::npos)
      << output;
}

TEST_F(StudentCliTest, RejectsRetakingAlreadySubmittedOpenTest) {
  TEST_SECTION("Open Tests: Blocks retaking a test already marked Submitted");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "2\n"  // View / Take Open Test
                             "2\n"  // Select test #2 (Submitted)
                             "\n"   // Pause for Enter
                             "6\n";

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("--- Math ---"), std::string::npos) << output;
  EXPECT_NE(output.find("--- Science ---"), std::string::npos) << output;
  EXPECT_NE(output.find("already marked as 'Submitted' and cannot be retaken."),
            std::string::npos)
      << output;
  EXPECT_TRUE(m_lastReturnedTest.is_null());
}

TEST_F(StudentCliTest, TakesOpenTestWithBackNavigationAndSubmitsGrade) {
  TEST_SECTION(
      "Open Tests: Interactive test session with 'back', grading, and wire "
      "payload");

  LoopbackServer server(defaultHandler());
  const std::string script = loginPrefix() +
                             "2\n"     // View / Take Open Test
                             "1\n"     // Select test #1 (Algebra Midterm)
                             "y\n"     // Confirm start
                             "5\n"     // Q1 wrong answer
                             "back\n"  // Go back to Q1
                             "4\n"     // Q1 corrected answer
                             "9\n"     // Q2 answer
                             "\n"      // Pause for Enter
                             "6\n";    // Exit

  const std::string output = runCliSession(server, script);

  EXPECT_NE(output.find("Ms. Smith"), std::string::npos) << output;
  EXPECT_NE(output.find("Test Submitted!"), std::string::npos) << output;
  EXPECT_NE(output.find("Grade: 100.00%"), std::string::npos) << output;

  ASSERT_FALSE(m_lastReturnedTest.is_null());
  EXPECT_EQ(m_lastReturnedTest.value("student_id", ""), kStudentId);
  EXPECT_EQ(m_lastReturnedTest.value("open_test_id", 0), 55);
  EXPECT_EQ(m_lastReturnedTest.value("status", ""), "Submitted");
  EXPECT_FLOAT_EQ(m_lastReturnedTest.value("grade", 0.0f), 100.0f);
  EXPECT_EQ(m_lastReturnedTest.value("return_test", ""), R"(["4","9"])");
  EXPECT_EQ(m_lastReturnedTest.value("wrong_answers", ""), "[]");
}

}  // namespace
