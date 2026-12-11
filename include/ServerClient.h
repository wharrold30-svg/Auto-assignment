#ifndef SERVER_CLIENT_H
#define SERVER_CLIENT_H
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "OpenTest.h"
#include "RealConnection.h"
#include "Test.h"
#include "nlohmann/json.hpp"

namespace AA {
namespace Client {
enum class TransportError {
  NotConnected,
  ConnectFailed,
  SendFailed,
  ReceiveFailed,
  InvalidJson,
};  // TransportError

template <typename T>
struct PaginatedResponse {
  std::vector<T> tests;
  size_t page = 1;
  size_t pageSize = 5;
  size_t totalItems = 0;
  size_t totalPages = 0;
};

class ServerClient {
 public:
  ServerClient(std::string host, std::uint16_t port);

  bool connect();
  bool reconnect();
  void disconnect();
  [[nodiscard]] bool isConnected() const noexcept;

  std::expected<nlohmann::json, TransportError> sendRequest(
      const nlohmann::json& payload);

  bool loadTestsForTeacher(const std::string& teacherId, size_t page,
                           size_t pageSize,
                           PaginatedResponse<AA::Test>& out_response);

  bool loadOpenTestsForTeacher(const std::string& teacherId, size_t page,
                               size_t pageSize,
                               PaginatedResponse<AA::OpenTest>& out_response);

  bool loadPaginatedTests(size_t page, size_t pageSize,
                          PaginatedResponse<AA::Test>& out_response,
                          const std::string& subject = "",
                          const std::string& excludeTeacherId = "");

  bool closeOpenTest(int openTestId, const std::string& teacherId = "");

  bool deleteTest(const std::string& testId, const std::string& teacherId = "");

  bool updateTest(const AA::Test& test, const std::string& teacherId = "");

  bool updateStudentGrade(const std::string& teacherId,
                          const std::string& studentId,
                          const std::string& testId, float newGrade);

 private:
  std::string m_host;
  std::uint16_t m_port;
  RealConnection m_conn;
  bool m_connected{false};
};  // ServerClient
}  // namespace Client
}  // namespace AA
#endif
