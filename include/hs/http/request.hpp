#pragma once

#include "hs/http/headers.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hs::http {

enum class Method { Get, Head, Post, Put, Delete, Patch, Options, Unknown };

std::string_view to_string(Method method) noexcept;
Method method_from_string(std::string_view text) noexcept;

struct Version {
  int major = 1;
  int minor = 1;
  friend bool operator==(Version, Version) = default;
};

struct HttpRequest {
  Method method = Method::Unknown;
  std::string method_text;
  std::string target;
  std::string path;
  std::string query;
  Version version;
  Headers headers;
  std::string body;
  std::unordered_map<std::string, std::string> path_params;
};

std::optional<std::string> percent_decode(std::string_view input);
bool split_target(std::string_view target, std::string& path, std::string& query);

}  // namespace hs::http
