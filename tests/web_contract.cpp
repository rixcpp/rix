/**
 * @file web_contract.cpp
 * @brief Integration test server for Rix HTTP and HTTPS web APIs.
 *
 * @details
 * Exercises routing, middleware, request context, response construction,
 * CORS, cookies, HEAD and OPTIONS, SSE, validation, file transfers, and
 * multipart uploads through an application used by integration tests.
 *
 * Optional environment variables enable additional test routes and
 * error handlers. The server prints its chosen listening port and waits
 * for standard input before initiating shutdown.
 *
 * @par Testing
 * The process can run over HTTP or HTTPS according to the supplied
 * command-line arguments. Its routes are intended for automated tests,
 * not as a production application or security reference.
 *
 * @see App
 * @see Request
 * @see Response
 * @see Validation
 */

#include <rix/rix.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

int main(int argc, char **argv)
{
  auto nested = rix::json("name", "example", "version", "1.0.0",
                          "available", true, "meta", rix::json("count", 2));
  if (nested["meta"]["count"] != 2 || nested["available"] != true)
    return 2;
  rix::ConcurrentServerConfig config;
  config.keep_alive = true;
  rix::App app{config};
  rix::CorsPolicy cors_policy;
  cors_policy.origins = {"https://allowed.example"};
  cors_policy.methods = {"GET", "POST", "PATCH"};
  cors_policy.headers = {"X-Token", "Content-Type"};
  cors_policy.exposed_headers = {"X-Visible"};
  cors_policy.credentials = true;
  cors_policy.max_age_seconds = 600;
  const std::string_view cors_mode = std::getenv("RIX_TEST_CORS")
                                         ? std::getenv("RIX_TEST_CORS")
                                         : "";
  if (cors_mode == "global")
    app.use(rix::cors(cors_policy));
  app.use([](rix::Request &req, rix::Next &next)
          {
    req.set("trace", "outer");
    auto response = next();
    response.header("X-Outer", "done");
    return response; });
  app.use([](rix::Request &req, rix::Next &next)
          {
    req.set("trace", "inner");
    auto response = next();
    response.header("X-Inner", "done");
    return response; });
  app.get("/", []
          { return "Hello from Rix!"; });
  app.get("/health", []
          { return rix::json("status", "ok"); });
  app.get("/cors-vary", []() -> rix::Response
          {
    rix::Response response;
    return response.header("Vary", "Accept-Encoding").text("vary"); });
  app.get("/cookies/read", [](const rix::Request &request)
          {
    if (auto value = request.cookie("session"))
      return rix::json("session", *value);
    return rix::json("session", nullptr); });
  app.get("/cookies/set", []() -> rix::Response
          {
    rix::CookieOptions options;
    options.path = "/app";
    options.domain = "example.com";
    options.secure = true;
    options.same_site = rix::SameSite::None;
    options.expires = "Wed, 21 Oct 2037 07:28:00 GMT";
    rix::Response response;
    response.cookie("session", "one", options)
            .cookie("other", "two")
            .delete_cookie("session", options)
            .text("cookies");
    return response; });
  app.get("/head-test", []
          { return "getbody"; });
  app.head("/head-test", []
           { return "metadata"; });
  app.get("/large-head", []
          { return std::string(100000, 'x'); });
  app.get("/sse", []() -> rix::Response
          {
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      auto comment = writer.comment("ready");
      if (!comment)
        return comment.error();
      auto first = writer.send({"first\nsecond", "update", "7", 1500});
      if (!first)
        return first.error();
      return writer.send({"next", {}, "8"});
    }); });
  app.get("/sse-disconnect", []() -> rix::Response
          {
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      for (int i = 0; i < 40; ++i)
      {
        if (writer.cancelled())
          return vix::Error{rix::operation_cancelled, "SSE cancelled"};
        auto sent = writer.send({std::string(1024, 'x'), {}, std::to_string(i)});
        if (!sent)
          return sent.error();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      return vix::Result<void>::success();
    }); });
  app.get("/sse-limit", []() -> rix::Response
          {
    rix::SseOptions options;
    options.max_events = 1;
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      auto first = writer.send({"first"});
      if (!first)
        return first.error();
      return writer.send({"second"});
    }, options); });
  app.get("/sse-shutdown", []() -> rix::Response
          {
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      auto started = writer.comment("started");
      if (!started)
        return started.error();
      while (!writer.cancelled())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      return vix::Error{rix::operation_cancelled, "SSE cancelled"};
    }); });
  app.get("/sse-slow", []() -> rix::Response
          {
    rix::SseOptions options;
    options.max_total_bytes = 4 * 1024 * 1024;
    options.max_events = 400;
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      for (int i = 0; i < 400; ++i)
      {
        auto sent = writer.send({std::string(8192, 'x')});
        if (!sent)
          return sent.error();
      }
      return vix::Result<void>::success();
    }, options); });
  app.patch("/patch-test", []
            { return "patched"; });
  app.get("/explicit-options", []
          { return "get"; });
  app.options("/explicit-options", []
              { return "explicit"; });
  app.get("/packages/{name}", [](const auto &req)
          { return rix::json("name", req.param("name")); });
  app.get("/packages/static", []
          { return "static"; });
  auto api = app.group("/api");
  if (cors_mode == "group")
    api.use(rix::cors(cors_policy));
  api.use([](rix::Request &req, rix::Next &next)
          {
    req.set("order", "parent");
    auto response = next();
    response.header("X-Group-Parent", "done");
    return response; });
  api.get("/ping", []
          { return "pong"; });
  {
    auto projects = api.group("/projects/{project}");
    projects.use([](rix::Request &req, rix::Next &next)
                 {
      req.set("order", req.context("order")->get<std::string>() + ",child");
      auto response = next();
      response.header("X-Group-Child", "done");
      return response; });
    projects.get("/item", [](const rix::Request &req)
                 { return rix::json(
                       "project", req.param("project"),
                       "order", *req.context("order")); }, [](rix::Request &req, rix::Next &next)
                 {
      req.set("order", req.context("order")->get<std::string>() + ",route");
      return next(); });
  }
  app.get("/api/projects/static/item", []
          { return "static project"; });
  try
  {
    app.get("/api/projects/{other}/item", []
            { return "duplicate"; });
    return 6;
  }
  catch (const std::invalid_argument &)
  {
  }
  try
  {
    (void)api.group("/bad/");
    return 7;
  }
  catch (const std::invalid_argument &)
  {
  }
  app.post("/packages", [](const auto &, auto &res)
           { res.created().json("message", "Package published"); });
  app.post("/echo", [](const auto &req, auto &res)
           {
    auto parsed = req.json_body();
    if (!parsed)
      res.status(400).json("error", "invalid JSON");
    else
      res.json(*parsed); });
  app.get("/search", [](const auto &req)
          { return rix::json("q", req.query("q"), "header", req.header("X-Test")); });
  app.get("/empty", [](const auto &, auto &res)
          { res.no_content(); });
  app.get("/unchanged", [](const auto &, auto &res)
          { res.not_modified(); });
  app.get("/discard", [](const auto &, auto &res)
          { res.file("/unused/rix-file").no_content(); });
  app.get("/fail", []() -> std::string
          { throw std::runtime_error("handler failure"); });
  app.get("/invalid-response", []() -> rix::Response
          {
    rix::Response response;
    return response.header("X-Invalid", "bad\r\nInjected: yes").text("invalid"); });
  app.get("/protected", [](const rix::Request &req)
          { return rix::json("trace", *req.context("trace")); }, [](rix::Request &req, rix::Next &next)
          {
    if (req.header("Authorization") != "Bearer test")
    {
      rix::Response denied;
      denied.status(401).json("error", "unauthorized");
      return denied;
    }
    auto response = next();
    response.header("X-Authorized", "yes");
    return response; });
  std::atomic<int> calls{0};
  std::atomic<int> completed_transfers{0};
  app.get("/completed-transfers", [&completed_transfers]
          { return rix::json("count", completed_transfers.load()); });
  app.get("/once", [&calls]
          { return std::to_string(++calls); }, [](rix::Request &, rix::Next &next)
          {
    auto response = next();
    try
    {
      (void)next();
      rix::Response error;
      error.status(500);
      return error;
    }
    catch (const std::logic_error &)
    {
      return response;
    } });
  app.post("/validate", [](const rix::Request &req) -> rix::Response
           {
    rix::Validation valid{req};
    valid.string("name", 1, 32).integer("count", 0, 100).boolean("available");
    if (auto error = valid.error())
      return *error;
    rix::Response response;
    response.json("name", valid.value().at("name"));
    return response; });
  app.post("/validate-throw", [](const rix::Request &req)
           {
    rix::Validation valid{req};
    valid.string("name", 1, 8);
    valid.require_valid();
    return rix::json("name", valid.value().at("name")); });
  rix::ValidationRules advanced_rules;
  {
    rix::ValidationRule user;
    user.name = "/user";
    user.type = rix::ValidationType::Object;
    advanced_rules.add(std::move(user));
    rix::ValidationRule name;
    name.name = "/user/name";
    name.type = rix::ValidationType::String;
    name.minimum_length = 2;
    name.maximum_length = 8;
    name.allowed_values = {"Ada", "Bob"};
    name.custom = [](const rix::Json &value)
    {
      return value.get<std::string>() != "Bob";
    };
    name.custom_message = "name is reserved";
    advanced_rules.add(std::move(name));
    rix::ValidationRule tags;
    tags.name = "tags";
    tags.type = rix::ValidationType::Array;
    tags.minimum_length = 1;
    tags.maximum_length = 2;
    tags.element_type = rix::ValidationType::String;
    advanced_rules.add(std::move(tags));
    rix::ValidationRule score;
    score.name = "score";
    score.type = rix::ValidationType::Number;
    score.minimum_number = 0;
    score.maximum_number = 1;
    advanced_rules.add(std::move(score));
    rix::ValidationRule age;
    age.name = "/user/age";
    age.type = rix::ValidationType::Integer;
    age.minimum_number = 0;
    age.maximum_number = 120;
    advanced_rules.add(std::move(age));
    rix::ValidationRule active;
    active.name = "active";
    active.type = rix::ValidationType::Boolean;
    advanced_rules.add(std::move(active));
    rix::ValidationRule note;
    note.name = "note";
    note.type = rix::ValidationType::String;
    note.required = false;
    advanced_rules.add(std::move(note));
    rix::ValidationRule limit;
    limit.source = rix::ValidationSource::Query;
    limit.name = "limit";
    limit.type = rix::ValidationType::Integer;
    limit.minimum_number = 1;
    limit.maximum_number = 10;
    advanced_rules.add(std::move(limit));
    rix::ValidationRule tag;
    tag.source = rix::ValidationSource::Query;
    tag.name = "tag";
    tag.type = rix::ValidationType::String;
    tag.required = false;
    tag.allowed_values = {"stable", "beta"};
    advanced_rules.add(std::move(tag));
    rix::ValidationRule id;
    id.source = rix::ValidationSource::Param;
    id.name = "id";
    id.type = rix::ValidationType::String;
    id.minimum_length = 1;
    id.maximum_length = 12;
    advanced_rules.add(std::move(id));
  }
  app.post("/advanced/{id}", [advanced_rules](const rix::Request &req)
           {
    rix::Validation valid{req};
    valid.apply(advanced_rules).require_valid();
    return rix::json(
        "name", valid.value().at("user").at("name"),
        "id", req.param("id")); });
  app.get("/validate/{name}", [](const rix::Request &req) -> rix::Response
          {
    rix::Validation valid{req};
    valid.param("name", 1, 32).query("tag", 1, 16);
    if (auto error = valid.error())
      return *error;
    rix::Response response;
    response.json("name", req.param("name"), "tag", req.query("tag"));
    return response; });
  if (const char *artifact = std::getenv("RIX_TEST_ARTIFACT"))
  {
    const std::string path = artifact;
    app.stream_post("/artifact", [path](rix::Request &req) -> rix::Response
                    {
      rix::Response response;
      auto stored = req.save_to(path);
      if (!stored)
        return response.status(500).json("error", "upload_failed");
      return response.created().json("bytes", stored.take()); }, [](rix::Request &req, rix::Next &next)
                    {
      if (req.header("Authorization") != "Bearer test")
      {
        rix::Response denied;
        denied.status(401).json("error", "unauthorized");
        return denied;
      }
      return next(); });
    app.get("/artifact", [path, &completed_transfers]() -> rix::Response
            {
      rix::Response response;
      return response.file(path).on_complete([&completed_transfers]
      {
        completed_transfers.fetch_add(1);
      }); });
    app.get("/artifact-missing", [path]() -> rix::Response
            {
      rix::Response response;
      return response.file(path + ".missing"); });
  }
  if (const char *partial = std::getenv("RIX_TEST_PARTIAL"))
  {
    const std::string path = partial;
    app.stream_post("/partial", [path](rix::Request &req) -> rix::Response
                    {
      rix::Response response;
      auto stored = req.save_to(path);
      if (!stored)
        return response.status(500).json("error", "upload_failed");
      return response.created().json("bytes", stored.take()); });
  }
  if (const char *directory = std::getenv("RIX_TEST_MULTIPART_DIR"))
  {
    rix::MultipartOptions options;
    options.storage_directory = directory;
    options.max_total_bytes = 2 * 1024 * 1024;
    options.max_part_bytes = 1024 * 1024;
    options.max_field_bytes = 256;
    options.max_parts = 6;
    options.max_files = 2;
    app.stream_post("/multipart", [options](rix::Request &req) -> rix::Response
                    {
      auto form = req.multipart(options);
      rix::Response response;
      if (!form)
      {
        const auto status = form.error().identity() == rix::multipart_limit_exceeded
            ? 413u
            : form.error().identity() == rix::malformed_multipart ? 400u : 500u;
        return response.status(status).json("error", "multipart_failed");
      }
      rix::Json fields = rix::Json::array(), files = rix::Json::array();
      for (const auto &[name, value] : form.value().fields)
        fields.push_back(rix::json("name", name, "value", value));
      for (const auto &file : form.value().files)
        files.push_back(rix::json("name", file.field_name, "filename", file.filename,
                                  "type", file.content_type, "path", file.path,
                                  "size", file.size));
      return response.json("fields", fields, "files", files); });
    options.storage_directory += "/missing-directory";
    app.stream_post("/multipart-storage-fail", [options](rix::Request &req) -> rix::Response
                    {
      auto form = req.multipart(options);
      rix::Response response;
      return response.status(form ? 200 : 500).json(
          "error", form ? "unexpected" : "storage_failed"); });
  }
  if (std::getenv("RIX_TEST_CUSTOM_ERRORS"))
  {
    app.on_error(rix::ErrorKind::NotFound,
                 [](const rix::Request &req, const rix::ErrorContext &)
                 {
                   if (req.path() == "/custom-handler-throws")
                     throw std::runtime_error("error handler failed");
                   rix::Response response;
                   return response.status(404).json("error", "custom_not_found");
                 });
    app.on_error(rix::ErrorKind::MethodNotAllowed,
                 [](const rix::Request &, const rix::ErrorContext &)
                 {
                   rix::Response response;
                   return response.status(405).text("Custom Method Not Allowed");
                 });
    app.on_error(rix::ErrorKind::Validation,
                 [](const rix::Request &, const rix::ErrorContext &context)
                 {
                   rix::Response response;
                   return response.status(400).json("field", context.field);
                 });
    app.on_error(rix::ErrorKind::Internal,
                 [](const rix::Request &, const rix::ErrorContext &context)
                 {
                   rix::Response response;
                   return response.status(500).json(
                       "error", "custom_internal",
                       "diagnostic_available", static_cast<bool>(context.exception));
                 });
  }
  try
  {
    app.get("/packages/{other}", []
            { return "duplicate"; });
    return 3;
  }
  catch (const std::invalid_argument &)
  {
  }

  std::atomic<int> run_status{0};
  std::thread serving([&]
                      {
    vix::Result<rix::ServerStats> result = [&]
    {
      if (argc != 3)
        return app.run(0);
      vix::tls::TlsServerOptions tls;
      tls.certificate_chain_file = argv[1];
      tls.private_key_file = argv[2];
      return app.run_https(0, std::move(tls));
    }();
    if (result && result.value().last_error)
      std::cerr << "LAST_ERROR " << result.value().last_error->message() << '\n';
    if (!result)
      std::cerr << "RUN_ERROR " << result.error().message() << '\n';
    run_status = result ? 0 : 1; });
  std::uint16_t port = 0;
  for (int i = 0; i < 200; ++i)
  {
    auto endpoint = app.local_endpoint();
    if (endpoint)
    {
      port = endpoint.value().port();
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (!port)
  {
    serving.join();
    return 4;
  }
  std::cout << "LISTENING " << port << std::endl;
  std::string line;
  std::getline(std::cin, line);
  auto stopped = app.stop();
  serving.join();
  return stopped && run_status == 0 ? 0 : 5;
}
