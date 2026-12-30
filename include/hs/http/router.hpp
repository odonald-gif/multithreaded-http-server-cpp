#pragma once

#include "hs/http/request.hpp"
#include "hs/http/response.hpp"

#include <functional>
#include <memory>
#include <string>

namespace hs::http {

using Handler = std::function<HttpResponse(const HttpRequest&)>;

class Router {
 public:
  Router();
  ~Router();

  Router(const Router& other);
  Router& operator=(const Router& other);
  Router(Router&& other) noexcept;
  Router& operator=(Router&& other) noexcept;

  void add(Method method, std::string pattern, Handler handler);
  HttpResponse dispatch(HttpRequest& request) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace hs::http
