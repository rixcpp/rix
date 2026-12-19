/**
 * @file web_app.cpp
 * @brief Web application example using the Rix framework.
 *
 * @details
 * Demonstrates the development of a web application
 * using the public Rix API and the Vix programming platform.
 *
 * This example provides:
 * - Application initialization.
 * - HTTP route registration.
 * - Dynamic route parameters.
 * - JSON response construction.
 * - REST-style resource operations.
 * - Nested route groups.
 * - Cross-Origin Resource Sharing (CORS).
 * - Request-body validation.
 * - Cookie reading and writing.
 * - Declarative validation rules.
 * - HTTP server execution.
 * - Console diagnostics through vix::print.
 *
 * @par Routing
 * The application registers HTTP GET, POST, and PATCH
 * routes with support for dynamic URL parameters.
 *
 * Nested route groups organize related endpoints
 * under common URL prefixes.
 *
 * @par CORS
 * The /api route group applies a CORS policy that
 * permits GET requests from http://localhost:3000.
 *
 * @par Request validation
 * The example demonstrates two validation approaches:
 * - Direct field validation using Validation.
 * - Reusable declarative rules using ValidationRules.
 *
 * Invalid requests are rejected through the Rix
 * validation error mechanism.
 *
 * @par Cookies
 * The /cookie endpoint reads an optional request cookie
 * and sets a cookie in the HTTP response.
 *
 * @par Server execution
 * The application starts an HTTP server on port 8080
 * using App::run().
 *
 * @par Error handling
 * Server startup or execution failures are reported
 * through vix::print.
 *
 * The application returns a nonzero exit code
 * when server execution fails.
 *
 * @see rix::App
 * @see rix::Request
 * @see rix::Response
 * @see rix::CorsPolicy
 * @see rix::Validation
 * @see rix::ValidationRules
 * @see vix::print
 */

#include <rix/rix.hpp>
#include <vix/Print.hpp>

#include <string>
#include <utility>

int main()
{
  rix::App app;

  app.get("/", []
          { return "Hello from Rix!"; });

  app.get("/health", []
          { return rix::json("status", "ok"); });

  app.get("/packages/{name}", [](const auto &req)
          { return rix::json(
                "name",
                req.param("name")); });

  app.post("/packages", [](const auto &, auto &res)
           { res.created().json(
                 "message",
                 "Package published"); });

  app.patch("/packages/{name}", [](const rix::Request &req)
            { return rix::json(
                  "updated",
                  req.param("name")); });

  auto api = app.group("/api");

  rix::CorsPolicy cors_policy;

  cors_policy.origins = {
      "http://localhost:3000"};

  cors_policy.methods = {
      "GET"};

  api.use(rix::cors(std::move(cors_policy)));

  auto packages = api.group("/packages");

  packages.get("/{name}", [](const rix::Request &req)
               { return rix::json(
                     "name",
                     req.param("name")); });

  app.post("/check", [](const rix::Request &req)
           {
    rix::Validation valid{req};

    valid.string("name", 1, 32)
         .require_valid();

    return rix::json(
        "name",
        valid.value().at("name")); });

  app.get("/cookie", [](const rix::Request &req) -> rix::Response
          {
    rix::Response response;

    return response
        .cookie(
            "visited",
            std::string(
                req.cookie("visited").value_or("yes")))
        .text("cookie set"); });

  rix::ValidationRules rules;

  rix::ValidationRule name_rule;

  name_rule.name = "name";
  name_rule.type = rix::ValidationType::String;
  name_rule.minimum_length = 1;
  name_rule.maximum_length = 32;

  rules.add(std::move(name_rule));

  app.post("/rules", [rules](const rix::Request &req)
           {
    rix::Validation valid{req};

    valid.apply(rules)
         .require_valid();

    return rix::json(
        "name",
        valid.value().at("name")); });

  auto result = app.run(8080);

  if (!result)
  {
    (void)vix::print(
        "Rix server failed:",
        result.error().message());

    return 1;
  }
}
