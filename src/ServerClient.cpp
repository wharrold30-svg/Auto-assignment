#include "ServerClient.h"

#include "nlohmann/json.hpp"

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

bool AA::Client::ServerClient::loadTestsForTeacher(
    const std::string& teacherId, size_t page, size_t pageSize,
    PaginatedResponse<AA::Test>& out_response) {
  nlohmann::json request = {
      {"data", "teacher"},
      {"action", "get_tests"},
      {"payload",
       {{"teacher_id", teacherId}, {"page", page}, {"page_size", pageSize}}}};
  auto res = sendRequest(request);
  if (!res) {
    return false;
  }
  nlohmann::json response = res.value();
  if (response.value("status", "") != "ok") {
    return false;
  }

  const auto& data =
      response.contains("payload") ? response["payload"] : response["result"];

  out_response.tests = data.value("tests", std::vector<AA::Test>{});
  out_response.page = data.value("page", size_t{1});
  out_response.pageSize = data.value("page_size", pageSize);
  out_response.totalItems = data.value("total_tests", size_t{0});
  out_response.totalPages = data.value("total_pages", size_t{0});

  return true;
}

bool AA::Client::ServerClient::loadOpenTestsForTeacher(
    const std::string& teacherId, size_t page, size_t pageSize,
    PaginatedResponse<AA::OpenTest>& out_response) {
  nlohmann::json request = {
      {"data", "teacher"},
      {"action", "get_open_tests"},
      {"payload",
       {{"teacher_id", teacherId}, {"page", page}, {"page_size", pageSize}}}};

  auto res = sendRequest(request);
  if (!res) {
    return false;
  }
  nlohmann::json response = res.value();
  if (response.value("status", "") != "ok") {
    return false;
  }

  const auto& data =
      response.contains("payload") ? response["payload"] : response["result"];

  out_response.tests = data.value("open_tests", std::vector<AA::OpenTest>{});
  out_response.page = data.value("page", size_t{1});
  out_response.pageSize = data.value("page_size", pageSize);
  out_response.totalItems = data.value("total_tests", size_t{0});
  out_response.totalPages = data.value("total_pages", size_t{0});

  return true;
}

bool AA::Client::ServerClient::closeOpenTest(int openTestId,
                                             const std::string& teacherId) {
  nlohmann::json payload = {{"open_test_id", openTestId}};
  if (!teacherId.empty()) {
    payload["teacher_id"] = teacherId;
  }

  nlohmann::json request = {{"data", "teacher"},
                            {"action", "close_open_test"},
                            {"payload", std::move(payload)}};

  auto res = sendRequest(request);
  if (!res) {
    return false;
  }

  const nlohmann::json& response = res.value();
  return response.value("status", "") == "ok";
}

bool AA::Client::ServerClient::loadPaginatedTests(
    size_t page, size_t pageSize, PaginatedResponse<AA::Test>& out_response,
    const std::string& subject, const std::string& excludeTeacherId) {
  nlohmann::json payload = {{"page", page}, {"page_size", pageSize}};
  if (!subject.empty()) {
    payload["subject"] = subject;
  }
  if (!excludeTeacherId.empty()) {
    payload["exclude_teacher_id"] = excludeTeacherId;
  }

  nlohmann::json request = {
      {"data", "test"}, {"action", "load_paginated"}, {"payload", payload}};

  auto res = sendRequest(request);
  if (!res) return false;

  nlohmann::json response = res.value();
  if (response.value("status", "") != "ok") return false;

  const auto& data =
      response.contains("payload") ? response["payload"] : response["result"];

  out_response.tests = data.value("tests", std::vector<AA::Test>{});
  out_response.page = data.value("page", size_t{1});
  out_response.pageSize = data.value("page_size", pageSize);
  out_response.totalItems = data.value("total_tests", size_t{0});
  out_response.totalPages = data.value("total_pages", size_t{0});

  return true;
}

bool AA::Client::ServerClient::deleteTest(const std::string& testId,
                                          const std::string& teacherId) {
  nlohmann::json payload = {{"test_id", testId}};
  if (!teacherId.empty()) {
    payload["teacher_id"] = teacherId;
  }

  nlohmann::json request = {
      {"data", "test"}, {"action", "delete"}, {"payload", std::move(payload)}};

  auto res = sendRequest(request);
  if (!res) {
    return false;
  }

  const nlohmann::json& response = res.value();
  return response.value("status", "") == "ok";
}

bool AA::Client::ServerClient::updateTest(const AA::Test& test,
                                          const std::string& teacherId) {
  nlohmann::json payload = {{"test", test}};
  if (!teacherId.empty()) {
    payload["teacher_id"] = teacherId;
  }

  nlohmann::json request = {{"data", "test"},
                            {"action", "update_with_questions"},
                            {"payload", std::move(payload)}};

  auto res = sendRequest(request);
  if (!res) {
    return false;
  }

  const nlohmann::json& response = res.value();
  return response.value("status", "") == "ok";
}
