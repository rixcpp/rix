#include <rix/rix.hpp>

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

int main()
{
  auto nested = rix::json("name", "example", "version", "1.0.0",
                          "available", true, "meta", rix::json("count", 2));
  if (nested["meta"]["count"] != 2 || nested["available"] != true) return 2;
  rix::ConcurrentServerConfig config;
  config.keep_alive = true;
  rix::App app{config};
  app.get("/", [] { return "Hello from Rix!"; });
  app.get("/health", [] { return rix::json("status", "ok"); });
  app.get("/packages/{name}", [](const auto &req)
  { return rix::json("name", req.param("name")); });
  app.get("/packages/static", [] { return "static"; });
  app.post("/packages", [](const auto &, auto &res)
  { res.created().json("message", "Package published"); });
  app.post("/echo", [](const auto &req, auto &res)
  {
    auto parsed = req.json_body();
    if (!parsed) res.status(400).json("error", "invalid JSON");
    else res.json(*parsed);
  });
  app.get("/search", [](const auto &req)
  { return rix::json("q", req.query("q"), "header", req.header("X-Test")); });
  app.get("/fail", []() -> std::string { throw std::runtime_error("handler failure"); });
  try { app.get("/packages/{other}", [] { return "duplicate"; }); return 3; }
  catch (const std::invalid_argument &) {}
  try { rix::Response{}.status(204); return 6; }
  catch (const std::invalid_argument &) {}

  std::atomic<int> run_status{0};
  std::thread serving([&]
  {
    auto result = app.run(0);
    if (result && result.value().last_error)
      std::cerr << "LAST_ERROR " << result.value().last_error->message() << '\n';
    if (!result) std::cerr << "RUN_ERROR " << result.error().message() << '\n';
    run_status = result ? 0 : 1;
  });
  std::uint16_t port = 0;
  for (int i = 0; i < 200; ++i)
  {
    auto endpoint = app.local_endpoint();
    if (endpoint) { port = endpoint.value().port(); break; }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (!port) { serving.join(); return 4; }
  std::cout << "LISTENING " << port << std::endl;
  std::string line;
  std::getline(std::cin, line);
  auto stopped = app.stop();
  serving.join();
  return stopped && run_status == 0 ? 0 : 5;
}
