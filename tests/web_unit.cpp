/**
 * @file web_api_contract.cpp
 * @brief Web API contracts, validation, and security tests for Rix.
 *
 * @details
 * Verifies the public web application interfaces provided by Rix,
 * including routing, middleware, validation, HTTP responses,
 * cookies, CORS policies, and Server-Sent Events configuration.
 *
 * This file tests:
 * - Route groups and middleware registration.
 * - Detection of ambiguous route patterns.
 * - Rejection of invalid error handlers.
 * - JSON request-body validation.
 * - Route parameter validation.
 * - Structured validation exceptions.
 * - HTTP response construction and serialization.
 * - Single-use middleware continuations.
 * - CORS policy configuration and security constraints.
 * - Multiple Set-Cookie response headers.
 * - Cookie name, value, and attribute validation.
 * - Declarative validation rule configuration.
 * - Invalid SSE producer rejection.
 * - Query parameter presence and empty-value handling.
 *
 * @par Test execution
 * Tests use the CHECK macro to verify expected behavior.
 *
 * A failed assertion prints the source file, line number,
 * and failed expression before terminating the process.
 *
 * @par Validation
 * The tests verify that invalid request data and invalid
 * configuration are rejected through the appropriate
 * validation mechanisms.
 *
 * ValidationFailure exceptions are inspected to confirm
 * that the expected diagnostic context is preserved.
 *
 * @par Security
 * The tests cover selected security-sensitive conditions,
 * including invalid cookie characters, unsafe cookie
 * attributes, invalid CORS origins, and incompatible
 * credentialed CORS policies.
 *
 * These tests do not constitute a complete security audit.
 *
 * @par Resource management
 * HTTP response ownership is exercised through move
 * operations and extraction of the underlying Vix response.
 *
 * @see App
 * @see Request
 * @see Response
 * @see Validation
 * @see ValidationRules
 * @see CorsPolicy
 * @see CookieOptions
 * @see SseProducer
 */

#include <rix/rix.hpp>

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#define CHECK(test)              \
  do                             \
  {                              \
    if (!(test))                 \
    {                            \
      std::fprintf(              \
          stderr,                \
          "failed: %s:%d: %s\n", \
          __FILE__,              \
          __LINE__,              \
          #test);                \
      std::abort();              \
    }                            \
  } while (false)

int main()
{
  rix::App app;

  auto group = app.group("/api");

  group.use([](rix::Request &, rix::Next &next)
            { return next(); });

  group.get("/items/{name}", [](const rix::Request &request)
            { return rix::json("name", request.param("name")); });

  bool conflict = false;

  try
  {
    app.get("/api/items/{other}", []
            { return "duplicate"; });
  }
  catch (const std::invalid_argument &)
  {
    conflict = true;
  }

  CHECK(conflict);

  bool invalid_handler = false;

  try
  {
    app.on_error(rix::ErrorKind::NotFound, {});
  }
  catch (const std::invalid_argument &)
  {
    invalid_handler = true;
  }

  CHECK(invalid_handler);

  vix::http::Request raw;

  const std::string json = "{\"name\":\"ok\"}";

  for (char ch : json)
  {
    raw.body.push_back(static_cast<std::byte>(ch));
  }

  const std::vector<std::pair<std::string, std::string>> params{
      {"id", "item_1"}};

  rix::Request request{raw, params};

  rix::Validation valid{request};

  valid.string("name", 1, 8)
      .param("id")
      .require_valid();

  CHECK(valid.value().at("name") == "ok");

  raw.body.clear();

  rix::Validation invalid{request};

  invalid.string("name");

  bool caught = false;

  try
  {
    invalid.require_valid();
  }
  catch (const rix::ValidationFailure &failure)
  {
    caught = failure.field() == "body";
  }

  CHECK(caught);

  rix::Response response;

  response.created().json("ok", true);

  CHECK(response.status_code() == 201);

  auto wire = std::move(response).take();

  CHECK(!wire.body.empty());

  rix::Next next{[]
                 {
                   return rix::Response{};
                 }};

  (void)next();

  bool second_call = false;

  try
  {
    (void)next();
  }
  catch (const std::logic_error &)
  {
    second_call = true;
  }

  CHECK(second_call);

  rix::CorsPolicy invalid_cors;

  invalid_cors.origins = {"*"};
  invalid_cors.methods = {"GET"};
  invalid_cors.credentials = true;

  bool rejected_cors = false;

  try
  {
    (void)rix::cors(invalid_cors);
  }
  catch (const std::invalid_argument &)
  {
    rejected_cors = true;
  }

  CHECK(rejected_cors);

  rix::Response cookies;

  cookies.cookie("a", "one")
      .cookie("b", "two");

  auto cookie_wire = std::move(cookies).take();

  CHECK(cookie_wire.headers.size() == 2);
  CHECK(cookie_wire.headers[0].name == "Set-Cookie");
  CHECK(cookie_wire.headers[1].name == "Set-Cookie");

  bool invalid_cookie = false;

  try
  {
    rix::Response bad;

    bad.cookie("bad\r\nname", "value");
  }
  catch (const std::invalid_argument &)
  {
    invalid_cookie = true;
  }

  CHECK(invalid_cookie);

  rix::ValidationRules rules;
  rix::ValidationRule bad_rule;

  bad_rule.name = "count";
  bad_rule.type = rix::ValidationType::Integer;
  bad_rule.minimum_length = 1;

  bool rejected_rule = false;

  try
  {
    rules.add(bad_rule);
  }
  catch (const std::invalid_argument &)
  {
    rejected_rule = true;
  }

  CHECK(rejected_rule);

  bool rejected_sse = false;

  try
  {
    rix::Response bad;

    bad.sse({});
  }
  catch (const std::invalid_argument &)
  {
    rejected_sse = true;
  }

  CHECK(rejected_sse);

  raw.target = "/items?empty=&count=0";

  CHECK(request.query_value("empty").has_value());
  CHECK(request.query_value("empty")->empty());
  CHECK(!request.query_value("missing"));

  invalid_cookie = false;

  try
  {
    rix::Response bad;

    bad.cookie("name", "bad;value");
  }
  catch (const std::invalid_argument &)
  {
    invalid_cookie = true;
  }

  CHECK(invalid_cookie);

  invalid_cookie = false;

  try
  {
    rix::CookieOptions options;

    options.same_site = rix::SameSite::None;

    rix::Response bad;

    bad.cookie("name", "value", options);
  }
  catch (const std::invalid_argument &)
  {
    invalid_cookie = true;
  }

  CHECK(invalid_cookie);

  invalid_cors.credentials = false;

  invalid_cors.origins = {
      "https://bad.example\r\nInjected: yes"};

  rejected_cors = false;

  try
  {
    (void)rix::cors(invalid_cors);
  }
  catch (const std::invalid_argument &)
  {
    rejected_cors = true;
  }

  CHECK(rejected_cors);
}
