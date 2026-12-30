#pragma once

#include <string_view>

namespace hs::http {

std::string_view reason_phrase(int code) noexcept;
bool status_allows_body(int code) noexcept;

}  // namespace hs::http
