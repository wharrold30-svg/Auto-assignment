#include "ServerClient.h"

AA::Client::ServerClient::ServerClient(std::string host, std::uint16_t port)
    : m_host{std::move(host)}, m_port{port}, m_conn{m_host, m_port} {}

void AA::Client::ServerClient::disconnect() {
  if (m_conn.isConnected()) {
    m_conn.closeSocket();
  }
  m_connected = false;
}

bool AA::Client::ServerClient::isConnected() const noexcept {
  return m_connected && m_conn.isConnected();
}

std::expected<nlohmann::json, AA::Client::TransportError>
AA::Client::ServerClient::sendRequest(const nlohmann::json& payload) {
  if (!isConnected()) {
    return std::unexpected(TransportError::NotConnected);
  }

  const std::string serialized = payload.dump();
  if (!m_conn.sx(serialized)) {
    disconnect();
    return std::unexpected(TransportError::SendFailed);
  }

  auto raw = m_conn.rx();
  if (!raw || raw->empty()) {
    disconnect();
    return std::unexpected(TransportError::ReceiveFailed);
  }

  try {
    auto ret{nlohmann::json::parse(*raw)};
    return std::expected<nlohmann::json, AA::Client::TransportError>{ret};
  } catch (const nlohmann::json::parse_error&) {
    return std::unexpected(TransportError::InvalidJson);
  }
}
