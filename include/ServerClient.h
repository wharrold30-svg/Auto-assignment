#ifndef SERVER_CLIENT_H
#define SERVER_CLIENT_H
#include <cstdint>
#include <expected>

#include "RealConnection.h"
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

class ServerClient {
 public:
  ServerClient(std::string host, std::uint16_t port);

  void disconnect();
  [[nodiscard]] bool isConnected() const noexcept;

  std::expected<nlohmann::json, TransportError> sendRequest(
      const nlohmann::json& payload);

 private:
  std::string m_host;
  std::uint16_t m_port;
  RealConnection m_conn;
  bool m_connected{false};
};  // ServerClient
}  // namespace Client
}  // namespace AA
#endif
