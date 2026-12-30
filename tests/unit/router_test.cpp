#include "hs/http/router.hpp"
#include "hs/util/logger.hpp"
#include "test_harness.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct LoggerGuard {
  LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
  ~LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
};

hs::http::HttpRequest make_req(hs::http::Method m, std::string path) {
  hs::http::HttpRequest req;
  req.method = m;
  req.method_text = std::string(hs::http::to_string(m));
  req.path = std::move(path);
  return req;
}

}  // namespace

TEST_CASE("router_dispatch_all_methods_404_405_head_options_501") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/items",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "list"); });
  router.add(hs::http::Method::Post, "/combo",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(201, "post"); });
  router.add(hs::http::Method::Get, "/combo",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "get"); });
  router.add(hs::http::Method::Post, "/writeonly",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "p"); });
  router.add(hs::http::Method::Delete, "/writeonly",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "d"); });
  router.add(hs::http::Method::Put, "/mut",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "put"); });
  router.add(hs::http::Method::Patch, "/mut",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "patch"); });

  // Explicit HEAD override and explicit OPTIONS override.
  router.add(hs::http::Method::Get, "/explicit",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "from-get"); });
  router.add(hs::http::Method::Head, "/explicit", [](const hs::http::HttpRequest&) {
    auto r = hs::http::HttpResponse::text(200, "");
    r.headers.set("X-Head", "explicit");
    return r;
  });
  router.add(hs::http::Method::Options, "/explicit", [](const hs::http::HttpRequest&) {
    auto r = hs::http::HttpResponse::text(200, "custom-opt");
    return r;
  });

  // Basic exact matches.
  {
    auto req = make_req(hs::http::Method::Get, "/items");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"list"});
  }
  {
    auto req = make_req(hs::http::Method::Put, "/mut");
    CHECK_EQ(router.dispatch(req).body, std::string{"put"});
    auto req2 = make_req(hs::http::Method::Patch, "/mut");
    CHECK_EQ(router.dispatch(req2).body, std::string{"patch"});
  }

  // Unmatched path -> 404 (including OPTIONS).
  {
    auto req = make_req(hs::http::Method::Get, "/missing");
    CHECK_EQ(router.dispatch(req).status, 404);
    auto opt = make_req(hs::http::Method::Options, "/missing");
    CHECK_EQ(router.dispatch(opt).status, 404);
  }

  // 405 with exact sorted Allow header.
  {
    auto req = make_req(hs::http::Method::Delete, "/items");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD"});
  }
  {
    auto req = make_req(hs::http::Method::Delete, "/combo");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, POST"});
  }
  {
    // No GET => Allow must not include HEAD.
    auto req = make_req(hs::http::Method::Get, "/writeonly");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"DELETE, POST"});
  }
  {
    // GET + explicit HEAD must not duplicate HEAD in Allow.
    auto req = make_req(hs::http::Method::Delete, "/explicit");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, OPTIONS"});
  }

  // HEAD fallback runs GET handler.
  {
    auto req = make_req(hs::http::Method::Head, "/items");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"list"});
  }
  // Explicit HEAD overrides GET fallback.
  {
    auto req = make_req(hs::http::Method::Head, "/explicit");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.headers.get("X-Head").value_or(""), std::string_view{"explicit"});
  }

  // Default OPTIONS returns 204 + sorted Allow; explicit OPTIONS overrides.
  {
    auto req = make_req(hs::http::Method::Options, "/combo");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 204);
    CHECK(resp.body.empty());
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, POST"});

    auto req2 = make_req(hs::http::Method::Options, "/explicit");
    const auto resp2 = router.dispatch(req2);
    CHECK_EQ(resp2.status, 200);
    CHECK_EQ(resp2.body, std::string{"custom-opt"});
  }

  // Method::Unknown returns 501 on BOTH registered and unregistered paths (501 precedes 404).
  {
    auto req1 = make_req(hs::http::Method::Unknown, "/items");
    CHECK_EQ(router.dispatch(req1).status, 501);
    auto req2 = make_req(hs::http::Method::Unknown, "/no-such-path");
    CHECK_EQ(router.dispatch(req2).status, 501);
  }
}

TEST_CASE("router_exceptions_validation_and_copy_move") {
  LoggerGuard log_guard;
  std::vector<std::string> logs;
  hs::util::Logger::instance().set_sink([&](std::string_view line) { logs.emplace_back(line); });

  hs::http::Router router;
  router.add(hs::http::Method::Get, "/throw-std",
             [](const hs::http::HttpRequest&) -> hs::http::HttpResponse {
               throw std::runtime_error("handler exploded");
             });
  router.add(hs::http::Method::Get, "/throw-int",
             [](const hs::http::HttpRequest&) -> hs::http::HttpResponse { throw 123; });

  {
    auto req = make_req(hs::http::Method::Get, "/throw-std");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 500);
  }
  {
    auto req = make_req(hs::http::Method::Get, "/throw-int");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 500);
  }
  REQUIRE(logs.size() >= 2u);
  CHECK(logs[0].find("handler exploded") != std::string::npos);
  CHECK(logs[1].find("unknown exception") != std::string::npos);

  // Registration validation errors.
  auto ok_handler = [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "ok"); };
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/throw-std", ok_handler),
                  std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Unknown, "/u", ok_handler), std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/empty-h", hs::http::Handler{}),
                  std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "", ok_handler), std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "no-slash", ok_handler), std::invalid_argument);

  // Copy and move semantics preserve routes cleanly.
  router.add(hs::http::Method::Get, "/ok", ok_handler);
  hs::http::Router copy_r(router);
  hs::http::Router moved_r(std::move(copy_r));
  auto req = make_req(hs::http::Method::Get, "/ok");
  CHECK_EQ(moved_r.dispatch(req).status, 200);
}
