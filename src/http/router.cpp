#include "hs/http/router.hpp"
#include "hs/util/logger.hpp"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hs::http {

namespace {

bool is_param_name_char(unsigned char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
         c == '-';
}

std::vector<std::string_view> split_path_segments(std::string_view path) {
  std::vector<std::string_view> out;
  if (path.size() <= 1) {
    return out;
  }
  const std::string_view rest = path.substr(1);
  std::size_t pos = 0;
  while (true) {
    const std::size_t slash = rest.find('/', pos);
    if (slash == std::string_view::npos) {
      out.push_back(rest.substr(pos));
      break;
    }
    out.push_back(rest.substr(pos, slash - pos));
    pos = slash + 1;
  }
  return out;
}

std::string build_allow_header(const std::vector<Method>& methods) {
  std::vector<std::string_view> names;
  names.reserve(methods.size() + 1);
  for (Method m : methods) {
    names.push_back(to_string(m));
    if (m == Method::Get) {
      names.push_back(to_string(Method::Head));
    }
  }
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());

  std::string out;
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (i > 0) {
      out.append(", ");
    }
    out.append(names[i]);
  }
  return out;
}

}  // namespace

struct Router::Impl {
  struct Segment {
    std::string text;
    bool is_param = false;
  };

  struct Route {
    Method method;
    std::string pattern;
    std::vector<Segment> segments;
    Handler handler;
  };

  static bool structurally_equivalent(const std::vector<Segment>& a,
                                      const std::vector<Segment>& b) noexcept {
    if (a.size() != b.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i].is_param != b[i].is_param) {
        return false;
      }
      if (!a[i].is_param && a[i].text != b[i].text) {
        return false;
      }
    }
    return true;
  }

  static bool is_more_specific(const Route& a, const Route& b) noexcept {
    const std::size_t n = a.segments.size();
    for (std::size_t i = 0; i < n; ++i) {
      if (a.segments[i].is_param != b.segments[i].is_param) {
        return !a.segments[i].is_param;
      }
    }
    return false;
  }

  static bool matches_segments(const Route& route,
                               const std::vector<std::string_view>& req_segments) noexcept {
    if (route.segments.size() != req_segments.size()) {
      return false;
    }
    for (std::size_t i = 0; i < route.segments.size(); ++i) {
      const Segment& seg = route.segments[i];
      if (seg.is_param) {
        if (req_segments[i].empty()) {
          return false;
        }
      } else {
        if (seg.text != req_segments[i]) {
          return false;
        }
      }
    }
    return true;
  }

  std::vector<Route> routes;
};

Router::Router() : impl_(std::make_unique<Impl>()) {}

Router::~Router() = default;

Router::Router(const Router& other)
    : impl_(other.impl_ ? std::make_unique<Impl>(*other.impl_) : std::make_unique<Impl>()) {}

Router& Router::operator=(const Router& other) {
  if (this != &other) {
    impl_ = other.impl_ ? std::make_unique<Impl>(*other.impl_) : std::make_unique<Impl>();
  }
  return *this;
}

Router::Router(Router&& other) noexcept = default;
Router& Router::operator=(Router&& other) noexcept = default;

void Router::add(Method method, std::string pattern, Handler handler) {
  if (!impl_) {
    impl_ = std::make_unique<Impl>();
  }
  if (method == Method::Unknown) {
    throw std::invalid_argument("Router::add: Method::Unknown is not allowed");
  }
  if (!handler) {
    throw std::invalid_argument("Router::add: empty handler is not allowed");
  }
  if (pattern.empty() || pattern[0] != '/') {
    throw std::invalid_argument("Router::add: pattern must start with '/'");
  }

  const auto raw_segments = split_path_segments(pattern);
  std::vector<Impl::Segment> parsed;
  parsed.reserve(raw_segments.size());
  std::unordered_set<std::string> seen_params;

  for (std::string_view raw : raw_segments) {
    if (!raw.empty() && raw[0] == ':') {
      const std::string_view name = raw.substr(1);
      if (name.empty()) {
        throw std::invalid_argument("Router::add: empty parameter name in pattern: " + pattern);
      }
      for (char ch : name) {
        if (!is_param_name_char(static_cast<unsigned char>(ch))) {
          throw std::invalid_argument("Router::add: invalid parameter name in pattern: " +
                                      pattern);
        }
      }
      std::string name_str(name);
      if (!seen_params.insert(name_str).second) {
        throw std::invalid_argument("Router::add: duplicate parameter name ':" + name_str +
                                    "' in pattern: " + pattern);
      }
      parsed.push_back(Impl::Segment{std::move(name_str), true});
    } else {
      parsed.push_back(Impl::Segment{std::string(raw), false});
    }
  }

  for (const auto& existing : impl_->routes) {
    if (existing.method == method &&
        Impl::structurally_equivalent(existing.segments, parsed)) {
      throw std::invalid_argument("Router::add: duplicate or ambiguous route for (" +
                                  std::string(to_string(method)) + ", " + pattern + ")");
    }
  }

  impl_->routes.push_back(
      Impl::Route{method, std::move(pattern), std::move(parsed), std::move(handler)});
}

HttpResponse Router::dispatch(HttpRequest& request) const {
  request.path_params.clear();

  if (request.method == Method::Unknown) {
    return HttpResponse::error(501);
  }
  if (!impl_ || request.path.empty() || request.path[0] != '/') {
    return HttpResponse::error(404);
  }

  const auto req_segments = split_path_segments(request.path);

  std::vector<const Impl::Route*> matched;
  for (const auto& route : impl_->routes) {
    if (Impl::matches_segments(route, req_segments)) {
      matched.push_back(&route);
    }
  }
  if (matched.empty()) {
    return HttpResponse::error(404);
  }

  const Impl::Route* selected = nullptr;
  for (const auto* r : matched) {
    const bool method_ok = (r->method == request.method) ||
                           (request.method == Method::Head && r->method == Method::Get);
    if (!method_ok) {
      continue;
    }
    if (!selected) {
      selected = r;
    } else if (Impl::is_more_specific(*r, *selected)) {
      selected = r;
    } else if (!Impl::is_more_specific(*selected, *r) && request.method == Method::Head &&
               r->method == Method::Head && selected->method != Method::Head) {
      selected = r;
    }
  }

  if (selected) {
    for (std::size_t i = 0; i < selected->segments.size(); ++i) {
      if (selected->segments[i].is_param) {
        request.path_params.emplace(selected->segments[i].text, std::string(req_segments[i]));
      }
    }
    try {
      return selected->handler(request);
    } catch (const std::exception& ex) {
      hs::util::log_error("Router handler exception for " +
                          std::string(to_string(request.method)) + " " + request.path + ": " +
                          ex.what());
      return HttpResponse::error(500);
    } catch (...) {
      hs::util::log_error("Router handler threw unknown exception for " +
                          std::string(to_string(request.method)) + " " + request.path);
      return HttpResponse::error(500);
    }
  }

  std::vector<Method> allowed;
  allowed.reserve(matched.size());
  for (const auto* r : matched) {
    allowed.push_back(r->method);
  }
  const std::string allow = build_allow_header(allowed);

  if (request.method == Method::Options) {
    HttpResponse resp;
    resp.status = 204;
    resp.headers.set("Allow", allow);
    return resp;
  }

  HttpResponse resp = HttpResponse::error(405);
  resp.headers.set("Allow", allow);
  return resp;
}

}  // namespace hs::http
