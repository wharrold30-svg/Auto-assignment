#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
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
#include "Gradebook.h"
#include "School.h"
#include "SchoolCLI.h"
#include "ServerClient.h"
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
    addr.sin_port = 0;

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
class SchoolCliTest : public ::testing::Test {
 protected:
  static constexpr int kPrimarySchoolId = 101;
  static constexpr int kSecondarySchoolId = 202;

  nlohmann::json m_lastTeacherPayload;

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

  static AA::School makeSampleSchool(int id = kPrimarySchoolId,
                                     const std::string& name = "Oakdale High",
                                     const std::string& addr = "100 Main St",
                                     const std::string& gbName = "MainGB") {
    AA::Gradebook gb{};
    if (!gbName.empty()) {
      gb.setName(gbName);
    }
    return AA::School(id, name, addr, gb);
  }

  LoopbackServer::HandlerFn defaultHandler() {
    return [this](const nlohmann::json& req) -> nlohmann::json {
      const std::string data = req.value("data", "");
      const std::string action = req.value("action", "");
      const auto& payload = req.value("payload", nlohmann::json::object());

      if (data == "school" && (action == "list" || action == "get_all")) {
        return makeOk(
            data, action,
            {{"schools",
              nlohmann::json::array({
                  makeSampleSchool(kSecondarySchoolId, "Pinecrest Academy",
                                   "200 Pine Rd", "PineGB"),
                  makeSampleSchool(kPrimarySchoolId, "Oakdale High",
                                   "100 Main St", "MainGB"),
              })}});
      }

      if (data == "school" && (action == "get" || action == "read")) {
        const int id = payload.value("school_id", 0);
        if (id == kPrimarySchoolId) {
          return makeOk(data, action, {{"school", makeSampleSchool(id)}});
        }
        if (id == kSecondarySchoolId) {
          return makeOk(
              data, action,
              {{"school", makeSampleSchool(id, "Pinecrest Academy",
                                           "200 Pine Rd", "PineGB")}});
        }
        return makeErr(data, action, "School not found");
      }

      if (data == "teacher" && (action == "add" || action == "create")) {
        m_lastTeacherPayload = payload;
        return makeOk(data, action,
                      {{"teacher_id", payload.value("teacher_id", "")},
                       {"school_id", payload.value("school_id", 0)}});
      }

      if (data == "teacher" && action == "update") {
        m_lastTeacherPayload = payload;
        return makeOk(data, action,
                      {{"teacher_id", payload.value("teacher_id", "")},
                       {"school_id", payload.value("school_id", 0)}});
      }

      return makeErr(data, action, "Unhandled school test action: " + action);
    };
  }

  std::string runCliSession(const LoopbackServer& server,
                            const std::string& input) {
    std::ostringstream out;
    try {
      AA::Client::ServerClient client("127.0.0.1", server.port());
      std::istringstream in(input);
      AA::Cli::SchoolCli cli(client, in, out);
      cli.run();
    } catch (const std::exception& ex) {
      out << "\n[UNCAUGHT EXCEPTION] " << ex.what() << "\n";
    } catch (...) {
      out << "\n[UNCAUGHT EXCEPTION] Unknown non-std::exception\n";
    }
    return out.str();
  }
};

// ============================================================================
// 4. Test Cases (Add more as you add methods to SchoolCli)
// ============================================================================

TEST_F(SchoolCliTest, ExitsImmediatelyWhenServerUnreachable) {
  TEST_SECTION("Connection Guard: Fails gracefully when server is offline");

  EXPECT_THROW(
      {
        AA::Client::ServerClient client("127.0.0.1", 1);
        std::istringstream in("5\n");
        std::ostringstream out;
        AA::Cli::SchoolCli cli(client, in, out);
        cli.run();
      },
      Connection::NetworkError);
}

TEST_F(SchoolCliTest, RequiresSelectedSchoolBeforeProtectedAction) {
  TEST_SECTION(
      "Selection Guard: Blocks school actions when no school is active");

  LoopbackServer server(defaultHandler());
  const std::string output = runCliSession(server, "2\n\n5\n");

  EXPECT_NE(output.find("Select a school first!"), std::string::npos) << output;
}

TEST_F(SchoolCliTest, SelectsSchoolAndDisplaysInfoBySchoolId) {
  TEST_SECTION("School Selection & Info: Queries and displays school_id");

  LoopbackServer server(defaultHandler());
  // 1 = Select School, "1" = first sorted school ("Oakdale High"),
  // 2 = View School Info, 5 = Exit
  const std::string output = runCliSession(server, "1\n1\n\n2\n\n5\n");

  EXPECT_NE(output.find("Oakdale High"), std::string::npos) << output;
  EXPECT_NE(output.find("101"), std::string::npos) << output;
  EXPECT_NE(output.find("100 Main St"), std::string::npos) << output;

  const auto reqs = server.receivedRequests();
  ASSERT_GE(reqs.size(), 2u);
  EXPECT_EQ(reqs[0].value("data", ""), "school");
  EXPECT_EQ(reqs[1].value("data", ""), "school");
  EXPECT_EQ(reqs[1]["payload"].value("school_id", 0), kPrimarySchoolId);
}

TEST_F(SchoolCliTest, ClearsActiveSchoolSelection) {
  TEST_SECTION("Clear School: Resets active school and re-triggers guard");

  LoopbackServer server(defaultHandler());
  // 1 -> select "1" -> 4 (Clear) -> 2 (View Info without selection) -> 5 (Exit)
  const std::string output = runCliSession(server, "1\n1\n\n4\n\n2\n\n5\n");

  EXPECT_NE(output.find("Active school cleared."), std::string::npos) << output;
  EXPECT_NE(output.find("Select a school first!"), std::string::npos) << output;
}

}  // namespace
