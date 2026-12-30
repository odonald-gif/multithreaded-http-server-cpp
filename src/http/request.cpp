#include "hs/http/request.hpp"

#include <cstddef>
#include <utility>

namespace hs::http {

namespace {

int hex_value(unsigned char c) noexcept {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'A' && c <= 'F') {
    return 10 + (c - 'A');
  }
  if (c >= 'a' && c <= 'f') {
    return 10 + (c - 'a');
  }
  return -1;
}

}  // namespace

std::string_view to_string(Method method) noexcept {
  switch (method) {
    case Method::Get:
      return "GET";
    case Method::Head:
      return "HEAD";
    case Method::Post:
      return "POST";
    case Method::Put:
      return "PUT";
    case Method::Delete:
      return "DELETE";
    case Method::Patch:
      return "PATCH";
    case Method::Options:
      return "OPTIONS";
    case Method::Unknown:
      return "UNKNOWN";
  }
  return "UNKNOWN";
}

Method method_from_string(std::string_view text) noexcept {
  if (text == "GET") {
    return Method::Get;
  }
  if (text == "HEAD") {
    return Method::Head;
  }
  if (text == "POST") {
    return Method::Post;
  }
  if (text == "PUT") {
    return Method::Put;
  }
  if (text == "DELETE") {
    return Method::Delete;
  }
  if (text == "PATCH") {
    return Method::Patch;
  }
  if (text == "OPTIONS") {
    return Method::Options;
  }
  return Method::Unknown;
}

std::optional<std::string> percent_decode(std::string_view input) {
  std::string out;
  out.reserve(input.size());

  for (std::size_t i = 0; i < input.size();) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c == 0x00) {
      return std::nullopt;
    }
    if (c == '%') {
      if (i + 2 >= input.size()) {
        return std::nullopt;
      }
      const int hi = hex_value(static_cast<unsigned char>(input[i + 1]));
      const int lo = hex_value(static_cast<unsigned char>(input[i + 2]));
      if (hi < 0 || lo < 0) {
        return std::nullopt;
      }
      const unsigned char decoded = static_cast<unsigned char>((hi << 4) | lo);
      if (decoded == 0x00) {
        return std::nullopt;
      }
      out.push_back(static_cast<char>(decoded));
      i += 3;
    } else {
      out.push_back(static_cast<char>(c));
      ++i;
    }
  }
  return out;
}

bool split_target(std::string_view target, std::string& path, std::string& query) {
  if (target.empty() || target[0] != '/') {
    return false;
  }
  for (char ch : target) {
    const unsigned char uc = static_cast<unsigned char>(ch);
    if (uc <= 0x20 || uc == 0x7F || uc == '#') {
      return false;
    }
  }

  const std::size_t qpos = target.find('?');
  const std::string_view raw_path =
      (qpos == std::string_view::npos) ? target : target.substr(0, qpos);
  const std::string_view raw_query =
      (qpos == std::string_view::npos) ? std::string_view{} : target.substr(qpos + 1);

  auto decoded = percent_decode(raw_path);
  if (!decoded.has_value()) {
    return false;
  }
  path = std::move(*decoded);
  query = std::string(raw_query);
  return true;
}

}  // namespace hs::http
