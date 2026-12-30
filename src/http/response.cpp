#include "hs/http/response.hpp"
#include "hs/http/status.hpp"
#include "hs/version.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>

namespace hs::http {

std::string http_date(std::chrono::system_clock::time_point tp) {
  static constexpr std::array<const char*, 7> kDays = {
      "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static constexpr std::array<const char*, 12> kMonths = {
      "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

  const auto secs = std::chrono::floor<std::chrono::seconds>(tp);
  const std::time_t t = static_cast<std::time_t>(secs.time_since_epoch().count());
  std::tm tm_utc{};
  if (::gmtime_r(&t, &tm_utc) == nullptr) {
    const std::time_t epoch = 0;
    (void)::gmtime_r(&epoch, &tm_utc);
  }

  const int wday = (tm_utc.tm_wday >= 0 && tm_utc.tm_wday < 7) ? tm_utc.tm_wday : 0;
  const int mon = (tm_utc.tm_mon >= 0 && tm_utc.tm_mon < 12) ? tm_utc.tm_mon : 0;

  char buf[40];
  const int len = std::snprintf(buf, sizeof(buf), "%s, %02d %s %04d %02d:%02d:%02d GMT",
                                kDays[static_cast<std::size_t>(wday)], tm_utc.tm_mday,
                                kMonths[static_cast<std::size_t>(mon)], tm_utc.tm_year + 1900,
                                tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
  if (len <= 0) {
    return "Thu, 01 Jan 1970 00:00:00 GMT";
  }
  const auto safe_len =
      static_cast<std::size_t>(len) < sizeof(buf) ? static_cast<std::size_t>(len) : sizeof(buf) - 1;
  return std::string(buf, safe_len);
}

HttpResponse HttpResponse::text(int status, std::string body, std::string content_type) {
  HttpResponse resp;
  resp.status = status;
  resp.body = std::move(body);
  if (!content_type.empty()) {
    resp.headers.set("Content-Type", std::move(content_type));
  }
  return resp;
}

HttpResponse HttpResponse::error(int status) {
  if (status_allows_body(status)) {
    return text(status, std::to_string(status) + " " + std::string(reason_phrase(status)) + "\n");
  }
  HttpResponse resp;
  resp.status = status;
  return resp;
}

std::string HttpResponse::serialize(bool include_body) const {
  Headers out = headers;
  if (!out.contains("Date")) {
    out.add("Date", http_date(std::chrono::system_clock::now()));
  }
  if (!out.contains("Server")) {
    out.add("Server", "hs/" + std::string(hs::version()));
  }

  const bool allows_body = status_allows_body(status);
  if (!allows_body) {
    out.erase("Content-Length");
  } else if (include_body) {
    out.set("Content-Length", std::to_string(body.size()));
  } else {
    if (!body.empty() || !out.contains("Content-Length")) {
      out.set("Content-Length", std::to_string(body.size()));
    }
  }

  std::string wire;
  wire.reserve(128 + out.size() * 32 + (allows_body && include_body ? body.size() : 0));
  wire.append("HTTP/1.1 ");
  wire.append(std::to_string(status));
  wire.push_back(' ');
  wire.append(reason_phrase(status));
  wire.append("\r\n");

  for (const auto& [name, value] : out) {
    wire.append(name);
    wire.append(": ");
    wire.append(value);
    wire.append("\r\n");
  }
  wire.append("\r\n");

  if (allows_body && include_body) {
    wire.append(body);
  }
  return wire;
}

}  // namespace hs::http
