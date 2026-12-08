#ifndef SERVER_FUNCTOR_H
#define SERVER_FUNCTOR_H

// Functor that runs a select()-based TCP reactor loop while offloading
// request processing (e.g., database queries) to a dedicated worker thread.

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

#include "Connection.h"

namespace AA {
class ServerFunctor {
 private:
  using ConnectPtr = std::shared_ptr<Connection::Connection>;

  Connection::Connection m_mainConn;
  int m_maxFd{0};
  std::vector<ConnectPtr> m_connectVec;

  std::function<void(Connection::ConnectContainer&)> m_process;
  bool m_writeNeeded;

 public:
  ServerFunctor(unsigned short port, std::string_view serverName,
                std::function<void(Connection::ConnectContainer&)> process,
                bool writeNeeded = true);

  void operator()();
};  // ServerFunctor
}  // namespace AA

#endif
