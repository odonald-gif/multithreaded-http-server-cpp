#pragma once

#include "hs/http/headers.hpp"

#include <chrono>
#include <string>

namespace hs::http {

std::string http_date(std::chrono::system_clock::time_point tp);

struct HttpResponse {
  int status = 200;
  Headers headers;
  std::string body;

  static HttpResponse text(int status, std::string body,
                           std::string content_type = "text/plain; charset=utf-8");
  static HttpResponse error(int status);
  std::string serialize(bool include_body = true) const;
};

}  // namespace hs::http
