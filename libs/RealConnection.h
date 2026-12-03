#ifndef REAL_CONNECTION_H
#define REAL_CONNECTION_H
#include <optional>

#include "Connection.h"
#include "IConnection.h"

class RealConnection : public IConnection {
  Connection::Connection m_conn;

 public:
  RealConnection(const std::string& host, int port) : m_conn(host, port) {}

  bool isConnected() const { return m_conn.isOpen(); }
  void closeSocket() { m_conn.closeSocket(); }

  bool sx(const std::string& msg) override { return m_conn.sx(msg); }

  std::optional<std::string> rx() override {
    return m_conn.rx();  // Assuming your Connection class has a corresponding
                         // rx() method
  }
};
#endif
