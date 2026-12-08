#include "ServerFunctor.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstring>
#include <format>
#include <iostream>
#include <mutex>
#include <queue>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "Log.h"

namespace {

// RAII guard for the non-blocking self-pipe used to interrupt select()
// whenever the worker thread finishes processing a request.
class WakeupPipe {
 private:
  int m_fds[2]{-1, -1};

 public:
  WakeupPipe() {
    if (pipe(m_fds) < 0) {
      throw Connection::NetworkError{std::string("pipe() failed: ") +
                                     std::strerror(errno)};
    }
    for (int fd : m_fds) {
      if (fd < 0 || fd >= FD_SETSIZE) {
        closeAll();
        throw Connection::NetworkError{
            "Wakeup pipe descriptor out of FD_SETSIZE range"};
      }
      const int flags = fcntl(fd, F_GETFL, 0);
      if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
      }
    }
  }

  ~WakeupPipe() { closeAll(); }

  WakeupPipe(const WakeupPipe&) = delete;
  WakeupPipe& operator=(const WakeupPipe&) = delete;

  int readFd() const noexcept { return m_fds[0]; }

  void notify() const noexcept {
    constexpr char kByte = 1;
    [[maybe_unused]] const ssize_t res = ::write(m_fds[1], &kByte, 1);
  }

  void drain() const noexcept {
    char buf[64];
    while (::read(m_fds[0], buf, sizeof(buf)) > 0) {
    }
  }

 private:
  void closeAll() noexcept {
    if (m_fds[0] >= 0) {
      ::close(m_fds[0]);
    }
    if (m_fds[1] >= 0) {
      ::close(m_fds[1]);
    }
    m_fds[0] = -1;
    m_fds[1] = -1;
  }
};

}  // namespace

AA::ServerFunctor::ServerFunctor(
    unsigned short port, std::string_view serverName,
    std::function<void(Connection::ConnectContainer&)> process,
    bool writeNeeded)
    : m_mainConn{Connection::PortListener{port}.startServer()},
      m_maxFd{m_mainConn.getSocket()},
      m_process{std::move(process)},
      m_writeNeeded{writeNeeded} {
  if (m_maxFd < 0 || m_maxFd >= FD_SETSIZE) {
    throw Connection::NetworkError{
        "Listening socket descriptor out of FD_SETSIZE range"};
  }

  std::cout << std::format(
      "The \"{}\" server is active, listening on port {} \tPID: {}\n",
      serverName, port, getpid());
}

void AA::ServerFunctor::operator()() {
  WakeupPipe wakeupPipe;

  // Thread-safe queues bridging the select() reactor thread and worker thread
  std::mutex inMtx;
  std::condition_variable_any inCv;
  std::queue<Connection::ConnectContainer> workQueue;

  std::mutex outMtx;
  std::queue<Connection::ConnectContainer> completedQueue;

  // Dedicated C++23 worker thread (auto-requests stop & joins on scope exit)
  std::jthread worker([this, &wakeupPipe, &inMtx, &inCv, &workQueue, &outMtx,
                       &completedQueue](std::stop_token stoken) {
    while (!stoken.stop_requested()) {
      Connection::ConnectContainer current;

      {
        std::unique_lock lock(inMtx);
        inCv.wait(lock, stoken, [&workQueue] { return !workQueue.empty(); });
        if (stoken.stop_requested() && workQueue.empty()) {
          return;
        }
        current = std::move(workQueue.front());
        workQueue.pop();
      }

      ConnectPtr conn = current.getConn();
      if (!conn || !conn->isOpen()) {
        continue;
      }

      try {
        m_process(current);
      } catch (const std::exception& e) {
        AA::SaveErrorLog(std::string("Worker m_process exception: ") +
                         e.what());
        continue;
      } catch (...) {
        AA::SaveErrorLog("Unknown exception in worker m_process");
        continue;
      }

      if (m_writeNeeded && conn->isOpen()) {
        {
          std::scoped_lock outLock(outMtx);
          completedQueue.push(std::move(current));
        }
        wakeupPipe.notify();
      }
    }
  });

  std::unordered_map<ConnectPtr, std::queue<std::string>> pendingWrites;
  sockaddr_in clientAddr{};
  socklen_t addrLen{sizeof(clientAddr)};
  constexpr int kKeepAliveOn{1};
  constexpr int kKeepIdleSec{300};

  auto hasPendingWrite = [&pendingWrites](const ConnectPtr& conn) -> bool {
    const auto it = pendingWrites.find(conn);
    return it != pendingWrites.end() && !it->second.empty();
  };

  auto queueWrite = [&pendingWrites](const ConnectPtr& conn, std::string data) {
    if (!conn || !conn->isOpen() || data.empty()) {
      return;
    }
    pendingWrites[conn].push(std::move(data));
  };

  auto dropConnection = [&pendingWrites,
                         this](std::vector<ConnectPtr>::iterator it)
      -> std::vector<ConnectPtr>::iterator {
    if (*it) {
      (*it)->closeSocket();
      pendingWrites.erase(*it);
    }
    return m_connectVec.erase(it);
  };

  while (true) {
    // 0. Drain completed responses from worker thread into pendingWrites
    {
      std::queue<Connection::ConnectContainer> readyResponses;
      {
        std::scoped_lock outLock(outMtx);
        readyResponses.swap(completedQueue);
      }
      while (!readyResponses.empty()) {
        auto& item = readyResponses.front();
        queueWrite(item.getConn(), item.getBuffer());
        readyResponses.pop();
      }
    }

    fd_set readSet;
    fd_set writeSet;
    FD_ZERO(&readSet);
    FD_ZERO(&writeSet);

    const int listenFd = m_mainConn.getSocket();
    if (listenFd < 0 || listenFd >= FD_SETSIZE) {
      throw Connection::NetworkError{
          "Listening socket descriptor out of FD_SETSIZE range"};
    }

    const int pipeReadFd = wakeupPipe.readFd();
    FD_SET(listenFd, &readSet);
    FD_SET(pipeReadFd, &readSet);
    m_maxFd = std::max(listenFd, pipeReadFd);

    for (auto it = m_connectVec.begin(); it != m_connectVec.end();) {
      const ConnectPtr& conn = *it;
      if (!conn || !conn->isOpen()) {
        it = dropConnection(it);
        continue;
      }

      const int fd = conn->getSocket();
      if (fd < 0 || fd >= FD_SETSIZE) {
        AA::SaveErrorLog(std::format(
            "Client fd {} out of FD_SETSIZE range; closing connection", fd));
        it = dropConnection(it);
        continue;
      }

      FD_SET(fd, &readSet);
      m_maxFd = std::max(m_maxFd, fd);

      if (hasPendingWrite(conn)) {
        FD_SET(fd, &writeSet);
      }
      ++it;
    }

    const int ready =
        select(m_maxFd + 1, &readSet, &writeSet, nullptr, nullptr);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      AA::SaveErrorLog(std::string("select() failed: ") + std::strerror(errno));
      continue;
    }

    // Drain wake-up pipe if triggered by the worker thread
    if (FD_ISSET(pipeReadFd, &readSet)) {
      wakeupPipe.drain();
    }

    // 1. Accept new incoming client connections
    if (FD_ISSET(listenFd, &readSet)) {
      addrLen = sizeof(clientAddr);
      const int clientFd =
          accept(listenFd, reinterpret_cast<sockaddr*>(&clientAddr), &addrLen);

      if (clientFd >= 0) {
        if (clientFd >= FD_SETSIZE) {
          AA::SaveErrorLog(
              std::format("Accepted fd {} exceeds FD_SETSIZE ({}); closing",
                          clientFd, FD_SETSIZE));
          ::close(clientFd);
        } else {
          auto workerConn = std::make_shared<Connection::Connection>(clientFd);
          bool sockOptOk = true;

          if (setsockopt(workerConn->getSocket(), SOL_SOCKET, SO_KEEPALIVE,
                         &kKeepAliveOn, sizeof(int)) < 0) {
            AA::SaveErrorLog(std::string("SO_KEEPALIVE failed: ") +
                             std::strerror(errno));
            sockOptOk = false;
          }

          if (sockOptOk &&
              setsockopt(workerConn->getSocket(), IPPROTO_TCP, TCP_KEEPIDLE,
                         &kKeepIdleSec, sizeof(int)) < 0) {
            AA::SaveErrorLog(std::string("TCP_KEEPIDLE failed: ") +
                             std::strerror(errno));
            sockOptOk = false;
          }

          if (!sockOptOk) {
            workerConn->closeSocket();
          } else {
            workerConn->setAddr(inet_ntoa(clientAddr.sin_addr));
            m_connectVec.push_back(std::move(workerConn));
          }
        }
      } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
        AA::SaveErrorLog(std::string("accept() failed: ") +
                         std::strerror(errno));
      }
    }

    // 2. Read phase -> read frames and enqueue onto worker thread
    bool enqueuedWork = false;
    for (auto it = m_connectVec.begin(); it != m_connectVec.end();) {
      ConnectPtr conn = *it;
      if (!conn || !conn->isOpen()) {
        it = dropConnection(it);
        continue;
      }

      const int fd = conn->getSocket();
      if (FD_ISSET(fd, &readSet)) {
        auto buffer = conn->rx();
        if (!buffer || *buffer == "exit") {
          it = dropConnection(it);
          continue;
        }
        {
          std::scoped_lock inLock(inMtx);
          workQueue.emplace(*buffer, std::move(conn));
        }
        enqueuedWork = true;
      }
      ++it;
    }

    if (enqueuedWork) {
      inCv.notify_one();
    }

    // 3. Write phase -> flush one queued message per writable socket per tick
    for (auto it = m_connectVec.begin(); it != m_connectVec.end();) {
      const ConnectPtr& conn = *it;
      const int fd = conn ? conn->getSocket() : -1;
      if (!conn || !conn->isOpen() || fd < 0 || fd >= FD_SETSIZE) {
        if (fd >= FD_SETSIZE) {
          AA::SaveErrorLog(std::format(
              "Client fd {} out of FD_SETSIZE range; closing connection", fd));
        }
        it = dropConnection(it);
        continue;
      }

      if (FD_ISSET(fd, &writeSet) && hasPendingWrite(conn)) {
        auto& q = pendingWrites[conn];
        if (!conn->sx(q.front())) {
          it = dropConnection(it);
          continue;
        }
        q.pop();
        if (q.empty()) {
          pendingWrites.erase(conn);
        }
      }
      ++it;
    }
  }
}
