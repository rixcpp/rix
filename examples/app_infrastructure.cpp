/**
 * @file app_infrastructure.cpp
 * @brief Application infrastructure example for Rix.
 *
 * @details
 * Demonstrates the application infrastructure provided
 * by Rix for building native HTTP and HTTPS services.
 *
 * This example covers:
 * - Application initialization and configuration.
 * - Middleware execution and request context propagation.
 * - HTTP response header customization.
 * - Declarative JSON request validation.
 * - REST-style resource creation.
 * - Streaming request-body storage.
 * - File download responses.
 * - Server-Sent Events (SSE).
 * - Multipart form processing.
 * - Route-specific authorization middleware.
 * - HTTP and HTTPS server execution.
 * - Console output through vix::print.
 *
 * @par Application middleware
 * Global middleware attaches contextual information
 * to incoming requests and adds a response header.
 *
 * Route-specific middleware validates the X-Demo-Key
 * header before allowing protected upload operations.
 *
 * @par Request validation
 * The POST /items endpoint validates JSON fields
 * using the Rix Validation API.
 *
 * Invalid input produces a structured validation
 * response without executing the remaining handler logic.
 *
 * @par File transfers
 * The POST /artifact endpoint stores request content
 * at the configured filesystem path.
 *
 * The GET /artifact endpoint serves the stored file.
 *
 * @par Multipart processing
 * Multipart form processing is enabled when
 * RIX_EXAMPLE_UPLOAD_DIR is configured.
 *
 * Upload size limits are explicitly configured
 * through MultipartOptions.
 *
 * @par Server-Sent Events
 * The GET /events endpoint demonstrates sending
 * structured events through SseWriter.
 *
 * @par Environment configuration
 * RIX_EXAMPLE_ARTIFACT specifies the artifact
 * storage destination.
 *
 * RIX_EXAMPLE_UPLOAD_DIR optionally enables
 * multipart upload handling.
 *
 * @par Server execution
 * HTTP runs on port 8080 when no TLS arguments
 * are supplied.
 *
 * HTTPS runs on port 8443 when a certificate chain
 * and private key are provided.
 *
 * @par Security
 * The example uses a fixed demonstration header
 * for upload authorization.
 *
 * Production applications require appropriate
 * authentication, authorization, and secure
 * filesystem access controls.
 *
 * @see rix::App
 * @see rix::Request
 * @see rix::Response
 * @see rix::Validation
 * @see rix::MultipartOptions
 * @see rix::SseWriter
 * @see vix::print
 */

#include <rix/rix.hpp>
#include <vix/Print.hpp>

#include <cstdlib>
#include <string>
#include <utility>

int main(int argc, char **argv)
{
  const char *artifact = std::getenv("RIX_EXAMPLE_ARTIFACT");

  if (!artifact)
  {
    (void)vix::print(
        "set RIX_EXAMPLE_ARTIFACT to a new file path");

    return 2;
  }

  const std::string path = artifact;

  rix::App app;

  app.use([](rix::Request &req, rix::Next &next)
          {
    req.set("scope", "demo");

    auto response = next();

    response.header("X-Rix-Example", "1");

    return response; });

  app.post("/items", [](const rix::Request &req) -> rix::Response
           {
    rix::Validation valid{req};

    valid.string("name", 1, 80)
         .integer("count", 0, 1000000);

    if (auto error = valid.error())
      return *error;

    rix::Response response;

    return response.created().json(
        "name",
        valid.value().at("name")); });

  app.stream_post(
      "/artifact",
      [path](rix::Request &req) -> rix::Response
      {
        auto saved = req.save_to(path);

        rix::Response response;

        if (!saved)
        {
          return response.status(500).json(
              "error",
              "upload_failed");
        }

        return response.created().json(
            "bytes",
            saved.take());
      },
      [](rix::Request &req, rix::Next &next)
      {
        if (req.header("X-Demo-Key") != "example")
        {
          rix::Response denied;

          return denied.status(401).json(
              "error",
              "unauthorized");
        }

        return next();
      });

  app.get("/artifact", [path]() -> rix::Response
          {
    rix::Response response;

    return response.file(path); });

  app.get("/events", []() -> rix::Response
          {
    rix::Response response;

    return response.sse(
        [](rix::SseWriter &writer) -> vix::Result<void>
        {
          auto first = writer.send({
              "ready",
              "status",
              "1",
              1000
          });

          if (!first)
            return first.error();

          return writer.send({
              "complete",
              "status",
              "2"
          });
        }); });

  if (const char *directory =
          std::getenv("RIX_EXAMPLE_UPLOAD_DIR"))
  {
    rix::MultipartOptions options;

    options.storage_directory = directory;
    options.max_total_bytes = 8 * 1024 * 1024;
    options.max_part_bytes = 4 * 1024 * 1024;

    app.stream_post(
        "/forms",
        [options](rix::Request &req) -> rix::Response
        {
          auto form = req.multipart(options);

          rix::Response response;

          if (!form)
          {
            const unsigned code =
                form.error().identity() ==
                        rix::multipart_limit_exceeded
                    ? 413
                : form.error().identity() ==
                        rix::malformed_multipart
                    ? 400
                    : 500;

            return response.status(code).json(
                "error",
                "upload_failed");
          }

          return response.created().json(
              "fields",
              form.value().fields.size(),
              "files",
              form.value().files.size());
        },
        [](rix::Request &req, rix::Next &next)
        {
          if (req.header("X-Demo-Key") != "example")
          {
            rix::Response denied;

            return denied.status(401).json(
                "error",
                "unauthorized");
          }

          return next();
        });
  }

  vix::Result<rix::ServerStats> result = [&]
  {
    if (argc != 3)
      return app.run(8080);

    vix::tls::TlsServerOptions tls;

    tls.certificate_chain_file = argv[1];
    tls.private_key_file = argv[2];

    return app.run_https(
        8443,
        std::move(tls));
  }();

  if (!result)
  {
    (void)vix::print(result.error().message());

    return 1;
  }
}
