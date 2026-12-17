#include <rix/rix.hpp>

#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char **argv)
{
  const char *artifact = std::getenv("RIX_EXAMPLE_ARTIFACT");
  if (!artifact) { std::cerr << "set RIX_EXAMPLE_ARTIFACT to a new file path\n"; return 2; }
  const std::string path = artifact;
  rix::App app;
  app.use([](rix::Request &req, rix::Next &next)
  {
    req.set("scope", "demo");
    auto response = next();
    response.header("X-Rix-Example", "1");
    return response;
  });
  app.post("/items", [](const rix::Request &req) -> rix::Response
  {
    rix::Validation valid{req};
    valid.string("name", 1, 80).integer("count", 0, 1000000);
    if (auto error = valid.error()) return *error;
    rix::Response response;
    return response.created().json("name", valid.value().at("name"));
  });
  app.stream_post("/artifact", [path](rix::Request &req) -> rix::Response
  {
    auto saved = req.save_to(path);
    rix::Response response;
    if (!saved) return response.status(500).json("error", "upload_failed");
    return response.created().json("bytes", saved.take());
  }, [](rix::Request &req, rix::Next &next)
  {
    if (req.header("X-Demo-Key") != "example")
    { rix::Response denied; return denied.status(401).json("error", "unauthorized"); }
    return next();
  });
  app.get("/artifact", [path]() -> rix::Response
  { rix::Response response; return response.file(path); });
  app.get("/events", []() -> rix::Response
  {
    rix::Response response;
    return response.sse([](rix::SseWriter &writer) -> vix::Result<void>
    {
      auto first = writer.send({"ready", "status", "1", 1000});
      if (!first) return first.error();
      return writer.send({"complete", "status", "2"});
    });
  });
  if (const char *directory = std::getenv("RIX_EXAMPLE_UPLOAD_DIR"))
  {
    rix::MultipartOptions options;
    options.storage_directory = directory;
    options.max_total_bytes = 8 * 1024 * 1024;
    options.max_part_bytes = 4 * 1024 * 1024;
    app.stream_post("/forms", [options](rix::Request &req) -> rix::Response
    {
      auto form = req.multipart(options);
      rix::Response response;
      if (!form)
      {
        const unsigned code = form.error().identity() == rix::multipart_limit_exceeded
            ? 413 : form.error().identity() == rix::malformed_multipart ? 400 : 500;
        return response.status(code).json("error", "upload_failed");
      }
      return response.created().json("fields", form.value().fields.size(),
                                     "files", form.value().files.size());
    }, [](rix::Request &req, rix::Next &next)
    {
      if (req.header("X-Demo-Key") != "example")
      { rix::Response denied; return denied.status(401).json("error", "unauthorized"); }
      return next();
    });
  }

  vix::Result<rix::ServerStats> result = [&]
  {
    if (argc != 3) return app.run(8080);
    vix::tls::TlsServerOptions tls;
    tls.certificate_chain_file = argv[1];
    tls.private_key_file = argv[2];
    return app.run_https(8443, std::move(tls));
  }();
  if (!result) { std::cerr << result.error().message() << '\n'; return 1; }
}
