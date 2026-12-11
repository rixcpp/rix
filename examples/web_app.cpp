#include <rix/rix.hpp>

#include <iostream>

int main()
{
  rix::App app;
  app.get("/", [] { return "Hello from Rix!"; });
  app.get("/health", [] { return rix::json("status", "ok"); });
  app.get("/packages/{name}", [](const auto &req)
  { return rix::json("name", req.param("name")); });
  app.post("/packages", [](const auto &, auto &res)
  { res.created().json("message", "Package published"); });

  auto result = app.run(8080);
  if (!result)
  {
    std::cerr << "Rix server failed: " << result.error().message() << '\n';
    return 1;
  }
}
