#include "hs/version.hpp"

#ifndef HS_VERSION
#error "HS_VERSION must be defined by the build system"
#endif

namespace hs {

std::string_view version() noexcept {
  return std::string_view{HS_VERSION};
}

}  // namespace hs
