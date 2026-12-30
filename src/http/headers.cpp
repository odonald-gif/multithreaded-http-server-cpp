#include "hs/http/headers.hpp"

#include <algorithm>
#include <utility>

namespace hs::http {

namespace {

unsigned char ascii_lower(unsigned char c) noexcept {
  if (c >= 'A' && c <= 'Z') {
    return static_cast<unsigned char>(c - 'A' + 'a');
  }
  return c;
}

std::string_view trim_ows(std::string_view s) noexcept {
  std::size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
    ++start;
  }
  std::size_t end = s.size();
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t')) {
    --end;
  }
  return s.substr(start, end - start);
}

}  // namespace

bool iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(static_cast<unsigned char>(a[i])) !=
        ascii_lower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

void Headers::add(std::string name, std::string value) {
  fields_.emplace_back(std::move(name), std::move(value));
}

void Headers::set(std::string name, std::string value) {
  auto it = std::find_if(fields_.begin(), fields_.end(),
                         [&](const Field& f) { return iequals(f.first, name); });
  if (it == fields_.end()) {
    fields_.emplace_back(std::move(name), std::move(value));
    return;
  }
  it->first = std::move(name);
  it->second = std::move(value);
  const std::string_view target_name = it->first;
  auto next_it = std::next(it);
  fields_.erase(std::remove_if(next_it, fields_.end(),
                               [&](const Field& f) { return iequals(f.first, target_name); }),
                fields_.end());
}

std::optional<std::string_view> Headers::get(std::string_view name) const {
  for (const auto& f : fields_) {
    if (iequals(f.first, name)) {
      return std::string_view{f.second};
    }
  }
  return std::nullopt;
}

std::vector<std::string_view> Headers::get_all(std::string_view name) const {
  std::vector<std::string_view> result;
  for (const auto& f : fields_) {
    if (iequals(f.first, name)) {
      result.emplace_back(f.second);
    }
  }
  return result;
}

bool Headers::contains(std::string_view name) const noexcept {
  for (const auto& f : fields_) {
    if (iequals(f.first, name)) {
      return true;
    }
  }
  return false;
}

std::size_t Headers::erase(std::string_view name) {
  const std::size_t before = fields_.size();
  std::erase_if(fields_, [&](const Field& f) { return iequals(f.first, name); });
  return before - fields_.size();
}

bool Headers::has_token(std::string_view name, std::string_view token) const {
  if (token.empty()) {
    return false;
  }
  for (const auto& f : fields_) {
    if (!iequals(f.first, name)) {
      continue;
    }
    const std::string_view val{f.second};
    std::size_t pos = 0;
    while (pos <= val.size()) {
      const std::size_t comma = val.find(',', pos);
      const std::string_view part =
          (comma == std::string_view::npos) ? val.substr(pos) : val.substr(pos, comma - pos);
      const std::string_view elem = trim_ows(part);
      if (!elem.empty() && iequals(elem, token)) {
        return true;
      }
      if (comma == std::string_view::npos) {
        break;
      }
      pos = comma + 1;
    }
  }
  return false;
}

std::size_t Headers::size() const noexcept {
  return fields_.size();
}

bool Headers::empty() const noexcept {
  return fields_.empty();
}

std::vector<Headers::Field>::const_iterator Headers::begin() const noexcept {
  return fields_.cbegin();
}

std::vector<Headers::Field>::const_iterator Headers::end() const noexcept {
  return fields_.cend();
}

}  // namespace hs::http
