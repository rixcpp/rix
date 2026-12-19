#if !defined(RIX_RIX_HPP)
#define RIX_RIX_HPP

/**
 * @file rix.hpp
 * @brief Main public header for the Rix C++ web framework.
 *
 * @details
 * Provides a single inclusion point for the public Rix
 * application programming interfaces.
 *
 * Rix is a C++ web framework built on the Vix programming
 * platform. It provides application-level abstractions
 * for HTTP request processing, routing, middleware,
 * response construction, validation, and server execution.
 *
 * The framework uses Vix components for fundamental
 * networking, HTTP processing, TLS, concurrency,
 * cancellation, and resource management.
 *
 * @par Getting started
 * Applications can include this header to access the
 * principal public interfaces without including each
 * component header individually.
 *
 * @code{.cpp}
 * #include <rix/rix.hpp>
 *
 * int main()
 * {
 *   rix::App app;
 *
 *   app.get("/", []()
 *   {
 *     return "Hello from Rix";
 *   });
 *
 *   auto result = app.run(8080);
 *
 *   if (!result)
 *     return 1;
 *
 *   return 0;
 * }
 * @endcode
 *
 * @par HTTP request processing
 * Request provides access to incoming HTTP requests,
 * including methods, headers, parameters, cookies,
 * and request bodies.
 *
 * Response provides operations for constructing HTTP
 * responses, including status codes, headers, JSON,
 * cookies, file transfers, and streaming responses.
 *
 * @see Request
 * @see Response
 *
 * @par Routing and middleware
 * App provides route registration, middleware composition,
 * error handling, and application lifecycle management.
 *
 * Middleware allows request processing to be composed
 * through explicit continuation operations.
 *
 * Route groups provide shared prefixes and middleware
 * configuration for related endpoints.
 *
 * @see App
 * @see App::Group
 * @see Middleware
 * @see Next
 *
 * @par Data representation and validation
 * Json exposes the nlohmann::json value type through
 * the Rix interface.
 *
 * Validation provides request validation operations,
 * while ValidationRules defines reusable validation
 * configurations.
 *
 * @see Json
 * @see Validation
 * @see ValidationRule
 * @see ValidationRules
 *
 * @par Error handling
 * ErrorKind and ErrorContext describe categories
 * and diagnostic information associated with
 * request-processing failures.
 *
 * ErrorHandler allows applications to configure
 * customized error responses.
 *
 * ValidationFailure represents a structured
 * request validation exception.
 *
 * @see ErrorKind
 * @see ErrorContext
 * @see ErrorHandler
 * @see ValidationFailure
 *
 * @par HTTP and HTTPS servers
 * Rix provides sequential and concurrent server
 * interfaces for HTTP and HTTPS processing.
 *
 * ServerConfig defines basic network and HTTP settings.
 *
 * ConcurrentServerConfig extends these settings with
 * bounded connection admission, handler execution,
 * message reservations, and streaming resource limits.
 *
 * HTTPS support uses Vix TLS facilities and requires
 * explicit TLS server configuration.
 *
 * @see HttpServer
 * @see HttpConcurrentServer
 * @see HttpsServer
 * @see HttpsConcurrentServer
 * @see ServerConfig
 * @see ConcurrentServerConfig
 *
 * @par Streaming
 * StreamExchange provides bounded incremental
 * request-body reading and response-body transmission.
 *
 * StreamingHandler defines the callback interface
 * used for streaming HTTP exchanges.
 *
 * @see StreamExchange
 * @see StreamingHandler
 *
 * @par Resource management
 * Rix exposes explicit resource limits, cancellation,
 * deadlines, and server lifecycle operations.
 *
 * Applications remain responsible for managing
 * resources allocated by their own handlers and
 * middleware.
 *
 * @par Security
 * Rix provides HTTP processing facilities and
 * configurable HTTPS transport protection.
 *
 * Applications must independently enforce
 * authentication, authorization, input validation,
 * and appropriate access to application resources.
 *
 * @par Header organization
 * Applications may include individual component
 * headers when they require only specific interfaces.
 *
 * Including this umbrella header is a convenience
 * and does not change the semantics of those APIs.
 *
 * @note
 * This header contains no application logic.
 * It aggregates public interface declarations.
 *
 * @note
 * Including this header does not initialize a server,
 * open network connections, or start request processing.
 *
 * @see App
 */

#include <rix/Json.hpp>
#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Errors.hpp>
#include <rix/Cors.hpp>
#include <rix/Cookies.hpp>
#include <rix/Router.hpp>
#include <rix/Server.hpp>
#include <rix/HttpsServer.hpp>
#include <rix/Stream.hpp>
#include <rix/Validation.hpp>
#include <rix/ValidationRules.hpp>

#endif // RIX_RIX_HPP
