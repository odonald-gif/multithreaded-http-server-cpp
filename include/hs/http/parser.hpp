#pragma once

#include "hs/http/request.hpp"

#include <cstddef>
#include <memory>
#include <string_view>

namespace hs::http {

struct ParserLimits {
  std::size_t max_request_line = 8 * 1024;
  std::size_t max_header_bytes = 16 * 1024;
  std::size_t max_headers = 100;
  std::size_t max_body = 1024 * 1024;
};

enum class ParseState { Incomplete, Complete, Error };

class RequestParser {
 public:
  explicit RequestParser(ParserLimits limits = {});
  ~RequestParser();

  RequestParser(const RequestParser& other);
  RequestParser& operator=(const RequestParser& other);
  RequestParser(RequestParser&& other) noexcept;
  RequestParser& operator=(RequestParser&& other) noexcept;

  ParseState feed(std::string_view data, std::size_t& consumed);
  bool headers_complete() const noexcept;
  bool expects_continue() const noexcept;
  const HttpRequest& request() const noexcept;
  HttpRequest take_request();
  int error_status() const noexcept;
  std::string_view error_message() const noexcept;
  bool has_partial_data() const noexcept;
  void reset();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace hs::http
