#include <rix/rix.hpp>

#include <iostream>
#include <utility>

int main()
{
  rix::App app;
  app.get("/", [] { return "Hello from Rix!"; });
  app.get("/health", [] { return rix::json("status", "ok"); });
  app.get("/packages/{name}", [](const auto &req)
  { return rix::json("name", req.param("name")); });
  app.post("/packages", [](const auto &, auto &res)
  { res.created().json("message", "Package published"); });
  app.patch("/packages/{name}", [](const rix::Request &req)
  { return rix::json("updated", req.param("name")); });
  auto api = app.group("/api");
  rix::CorsPolicy cors_policy;
  cors_policy.origins = {"http://localhost:3000"};
  cors_policy.methods = {"GET"};
  api.use(rix::cors(std::move(cors_policy)));
  auto packages = api.group("/packages");
  packages.get("/{name}", [](const rix::Request &req)
  { return rix::json("name", req.param("name")); });
  app.post("/check", [](const rix::Request &req)
  {
    rix::Validation valid{req};
    valid.string("name", 1, 32).require_valid();
    return rix::json("name", valid.value().at("name"));
  });
  app.get("/cookie", [](const rix::Request &req) -> rix::Response
  {
    rix::Response response;
    return response.cookie("visited", std::string(req.cookie("visited").value_or("yes")))
                   .text("cookie set");
  });

  auto result = app.run(8080);
  if (!result)
  {
    std::cerr << "Rix server failed: " << result.error().message() << '\n';
    return 1;
  }
}
