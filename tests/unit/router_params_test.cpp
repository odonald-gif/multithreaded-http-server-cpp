#include "hs/http/request.hpp"
#include "hs/http/router.hpp"
#include "test_harness.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

namespace {

hs::http::HttpRequest req_from_target(hs::http::Method m, std::string_view target) {
  hs::http::HttpRequest req;
  req.method = m;
  req.method_text = std::string(hs::http::to_string(m));
  req.target = std::string(target);
  REQUIRE(hs::http::split_target(target, req.path, req.query));
  return req;
}

}  // namespace

TEST_CASE("router_params_single_and_multiple_and_percent_decoded") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/users/:id", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(200, "user=" + r.path_params.at("id"));
  });
  router.add(hs::http::Method::Get, "/users/:user_id/posts/:post_id",
             [](const hs::http::HttpRequest& r) {
               return hs::http::HttpResponse::text(
                   200, r.path_params.at("user_id") + ":" + r.path_params.at("post_id"));
             });
  router.add(hs::http::Method::Get, "/hello/:name", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(200, "Hello, " + r.path_params.at("name") + "!");
  });
  router.add(hs::http::Method::Get, "/users/:id/tags/:tag", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(
        200, r.path_params.at("id") + "|" + r.path_params.at("tag"));
  });

  {
    auto req = req_from_target(hs::http::Method::Get, "/users/42");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"user=42"});
    CHECK_EQ(req.path_params.at("id"), std::string{"42"});
  }
  {
    auto req = req_from_target(hs::http::Method::Get, "/users/7/posts/99");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"7:99"});
  }
  {
    auto req = req_from_target(hs::http::Method::Get, "/hello/Jane%20Doe?x=1");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"Hello, Jane Doe!"});
    CHECK_EQ(req.query, std::string{"x=1"});
  }
  {
    // No double-decoding: %25 -> %, %2B -> +.
    auto req = req_from_target(hs::http::Method::Get, "/users/100%25/tags/c%2B%2B");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"100%|c++"});
  }
  {
    // UTF-8 percent-decoded param.
    auto req = req_from_target(hs::http::Method::Get, "/hello/caf%C3%A9");
    const auto resp = router.dispatch(req);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"Hello, caf\xC3\xA9!"});
  }
}

TEST_CASE("router_params_literal_over_param_precedence_both_orders") {
  auto check_precedence = [](bool literal_first) {
    hs::http::Router router;
    auto add_lit = [&]() {
      router.add(hs::http::Method::Get, "/users/me", [](const hs::http::HttpRequest& r) {
        CHECK(r.path_params.empty());
        return hs::http::HttpResponse::text(200, "literal-me");
      });
    };
    auto add_param = [&]() {
      router.add(hs::http::Method::Get, "/users/:id", [](const hs::http::HttpRequest& r) {
        return hs::http::HttpResponse::text(200, "param-" + r.path_params.at("id"));
      });
    };
    if (literal_first) {
      add_lit();
      add_param();
    } else {
      add_param();
      add_lit();
    }

    auto r_me = req_from_target(hs::http::Method::Get, "/users/me");
    CHECK_EQ(router.dispatch(r_me).body, std::string{"literal-me"});
    CHECK(r_me.path_params.empty());

    auto r_42 = req_from_target(hs::http::Method::Get, "/users/42");
    CHECK_EQ(router.dispatch(r_42).body, std::string{"param-42"});
    CHECK_EQ(r_42.path_params.at("id"), std::string{"42"});
  };

  check_precedence(true);
  check_precedence(false);

  // Multi-segment left-to-right precedence: /users/admin/:section beats /users/:id/settings.
  hs::http::Router r2;
  r2.add(hs::http::Method::Get, "/users/:id/settings", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(200, "by-id:" + r.path_params.at("id"));
  });
  r2.add(hs::http::Method::Get, "/users/admin/:section", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(200, "admin:" + r.path_params.at("section"));
  });

  auto req = req_from_target(hs::http::Method::Get, "/users/admin/settings");
  const auto resp = r2.dispatch(req);
  CHECK_EQ(resp.status, 200);
  CHECK_EQ(resp.body, std::string{"admin:settings"});
  CHECK_EQ(req.path_params.size(), 1u);
  CHECK_EQ(req.path_params.at("section"), std::string{"settings"});
  CHECK(!req.path_params.contains("id"));
}

TEST_CASE("router_params_empty_segments_405_head_options_and_stale_clear") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/users/:id", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(200, "get:" + r.path_params.at("id"));
  });
  router.add(hs::http::Method::Post, "/users/:id", [](const hs::http::HttpRequest& r) {
    return hs::http::HttpResponse::text(201, "post:" + r.path_params.at("id"));
  });
  router.add(hs::http::Method::Get, "/users/:id/posts", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "posts");
  });
  router.add(hs::http::Method::Post, "/users/special", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "special-post");
  });

  // Empty segments and wrong segment counts -> 404.
  for (std::string_view p : {"/users/", "/users//posts", "/users", "/users/42/extra"}) {
    auto req = req_from_target(hs::http::Method::Get, p);
    CHECK_EQ(router.dispatch(req).status, 404);
  }

  // 405, OPTIONS, HEAD on parameterized route.
  {
    auto del = req_from_target(hs::http::Method::Delete, "/users/77");
    const auto resp = router.dispatch(del);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, POST"});
  }
  {
    auto opt = req_from_target(hs::http::Method::Options, "/users/77");
    const auto resp = router.dispatch(opt);
    CHECK_EQ(resp.status, 204);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, POST"});
  }
  {
    auto head = req_from_target(hs::http::Method::Head, "/users/77");
    const auto resp = router.dispatch(head);
    CHECK_EQ(resp.status, 200);
    CHECK_EQ(resp.body, std::string{"get:77"});
    CHECK_EQ(head.path_params.at("id"), std::string{"77"});
  }

  // Mixed literal + param across different methods.
  {
    auto g = req_from_target(hs::http::Method::Get, "/users/special");
    CHECK_EQ(router.dispatch(g).body, std::string{"get:special"});
    auto p = req_from_target(hs::http::Method::Post, "/users/special");
    CHECK_EQ(router.dispatch(p).body, std::string{"special-post"});
    auto d = req_from_target(hs::http::Method::Delete, "/users/special");
    const auto resp = router.dispatch(d);
    CHECK_EQ(resp.status, 405);
    CHECK_EQ(resp.headers.get("Allow").value_or(""), std::string_view{"GET, HEAD, POST"});
  }

  // Stale path_params cleared on reused HttpRequest.
  {
    auto req = req_from_target(hs::http::Method::Get, "/users/99");
    CHECK_EQ(router.dispatch(req).status, 200);
    CHECK_EQ(req.path_params.at("id"), std::string{"99"});
    req.path = "/missing";
    CHECK_EQ(router.dispatch(req).status, 404);
    CHECK(req.path_params.empty());
  }
}

TEST_CASE("router_params_invalid_and_ambiguous_registrations") {
  hs::http::Router router;
  auto h = [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "ok"); };

  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/users/:", h), std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/users/:id/items/:id", h),
                  std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/users/:a:b", h), std::invalid_argument);
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/users/:bad name", h), std::invalid_argument);

  router.add(hs::http::Method::Get, "/users/:id", h);
  // Structurally equivalent pattern for same method rejected.
  CHECK_THROWS_AS(router.add(hs::http::Method::Get, "/users/:uid", h), std::invalid_argument);
  // Different method on structurally equivalent pattern allowed.
  router.add(hs::http::Method::Post, "/users/:uid", h);
}
