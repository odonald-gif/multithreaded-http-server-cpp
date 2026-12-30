#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hs::http {

bool iequals(std::string_view a, std::string_view b) noexcept;

class Headers {
 public:
  using Field = std::pair<std::string, std::string>;

  void add(std::string name, std::string value);
  void set(std::string name, std::string value);
  std::optional<std::string_view> get(std::string_view name) const;
  std::vector<std::string_view> get_all(std::string_view name) const;
  bool contains(std::string_view name) const noexcept;
  std::size_t erase(std::string_view name);
  bool has_token(std::string_view name, std::string_view token) const;

  std::size_t size() const noexcept;
  bool empty() const noexcept;
  std::vector<Field>::const_iterator begin() const noexcept;
  std::vector<Field>::const_iterator end() const noexcept;

 private:
  std::vector<Field> fields_;
};

}  // namespace hs::http
