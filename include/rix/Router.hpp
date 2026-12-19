#if !defined(RIX_ROUTER_HPP)
#define RIX_ROUTER_HPP

/**
 * @file Router.hpp
 * @brief HTTP routing, middleware composition, and application lifecycle.
 *
 * @details
 * Defines the core application programming interface of the Rix
 * web framework.
 *
 * This header provides:
 * - Next: A single-use middleware continuation.
 * - Middleware: A request-processing middleware callback.
 * - App: The application router and server lifecycle manager.
 * - App::Group: A registration handle for grouped routes.
 *
 * Applications can register HTTP routes, compose middleware,
 * configure error handlers, and serve requests over HTTP or HTTPS.
 *
 * @par Request processing
 * A request is dispatched to a matching route. Registered
 * middleware can inspect the request, return a response, or
 * delegate processing through a Next continuation.
 *
 * Route handlers support multiple callable signatures and
 * several response representations.
 *
 * @par Configuration and execution
 * Routes, middleware, and error handlers form the application's
 * request-processing configuration.
 *
 * The application exposes explicit operations to start HTTP or
 * HTTPS serving, request shutdown, and inspect the listening
 * endpoint.
 *
 * @par Concurrency
 * Application serving uses the bounded concurrent server
 * infrastructure provided by Rix and Vix.
 *
 * Application handlers and middleware must account for
 * concurrent request execution and shared mutable state.
 *
 * @par Security
 * Routing and middleware do not automatically provide
 * authentication, authorization, or input validation.
 *
 * Applications must enforce their own security requirements.
 *
 * @see Next
 * @see Middleware
 * @see App
 * @see Request
 * @see Response
 */

#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Errors.hpp>
#include <rix/Server.hpp>

#include <vix/tls/TlsConfig.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace rix
{
  /**
   * @brief Represents the next operation in a middleware chain.
   *
   * @details
   * Next encapsulates a continuation that allows middleware
   * to delegate request processing to subsequent middleware
   * or ultimately to the matched route handler.
   *
   * Calling the continuation returns the Response produced
   * by the remaining request-processing chain.
   *
   * @par Single-use contract
   * A Next instance can be invoked at most once.
   *
   * Attempting to invoke the same instance more than once
   * throws std::logic_error.
   *
   * The continuation is marked as used before its action
   * executes. If the action throws, it cannot be retried
   * through the same Next instance.
   *
   * @par Ownership
   * Next owns its callable action.
   *
   * Copy and move operations are disabled to prevent ordinary
   * copying or transfer of its invocation state.
   *
   * @par Example
   * @code{.cpp}
   * rix::Middleware middleware =
   *     [](rix::Request &request, rix::Next &next)
   *         -> rix::Response
   * {
   *   // Perform work before the next middleware.
   *
   *   auto response = next();
   *
   *   // Modify the response after downstream processing.
   *   response.header("X-Framework", "Rix");
   *
   *   return response;
   * };
   * @endcode
   *
   * @note
   * Middleware may return a Response without invoking Next,
   * thereby ending that middleware chain.
   *
   * @warning
   * A Next reference must not be retained beyond its
   * valid execution lifetime.
   *
   * Next does not provide concurrent invocation guarantees.
   *
   * @see Middleware
   * @see App::use()
   */
  class Next final
  {
  public:
    /**
     * @brief Constructs a middleware continuation.
     *
     * @param action
     *   Callable producing the response from the
     *   remaining request-processing chain.
     *
     * @note
     * The callable is moved into the Next instance.
     */
    explicit Next(std::function<Response()> action)
        : action_(std::move(action))
    {
    }

    /// Copy construction is disabled.
    Next(const Next &) = delete;

    /// Copy assignment is disabled.
    Next &operator=(const Next &) = delete;

    /// Move construction is disabled.
    Next(Next &&) = delete;

    /// Move assignment is disabled.
    Next &operator=(Next &&) = delete;

    /**
     * @brief Invokes the next operation in the middleware chain.
     *
     * @details
     * Marks the continuation as used and invokes its
     * stored callable.
     *
     * The resulting Response is returned to the caller.
     *
     * @return
     *   Response produced by the continuation.
     *
     * @throws std::logic_error
     *   If this continuation has already been invoked.
     *
     * @throws std::bad_function_call
     *   If the stored callable is empty.
     *
     * @note
     * Exceptions thrown by the callable are not caught
     * by this function.
     *
     * @warning
     * This operation must not be invoked concurrently
     * on the same Next instance.
     */
    Response operator()()
    {
      if (called_)
        throw std::logic_error(
            "middleware continuation already used");

      called_ = true;
      return action_();
    }

  private:
    /// Owned continuation action.
    std::function<Response()> action_;

    /// Tracks whether the continuation has been invoked.
    bool called_{};
  };

  /**
   * @brief Callback type for request-processing middleware.
   *
   * @details
   * Middleware receives a mutable Request reference and
   * a single-use Next continuation.
   *
   * It may inspect or modify request-local context,
   * return an immediate response, or invoke Next to
   * delegate processing.
   *
   * @par Parameters
   * - Request &: Request being processed.
   * - Next &: Continuation for downstream processing.
   *
   * @par Return value
   * A Response representing the middleware result.
   *
   * @par Example
   * @code{.cpp}
   * rix::Middleware logger =
   *     [](rix::Request &request, rix::Next &next)
   *         -> rix::Response
   * {
   *   // Inspect the request method.
   *   auto method = request.method();
   *
   *   return next();
   * };
   * @endcode
   *
   * @warning
   * Middleware must respect the lifetime of Request
   * and Next and synchronize access to external
   * mutable state when necessary.
   *
   * @see Next
   * @see App::use()
   */
  using Middleware =
      std::function<Response(Request &, Next &)>;

  /**
   * @brief Represents a Rix HTTP application.
   *
   * @details
   * App manages the registration of HTTP routes,
   * middleware, error handlers, and the lifecycle
   * of its underlying server.
   *
   * Routes are associated with HTTP methods and
   * path patterns.
   *
   * Each route has an application handler and may
   * have its own middleware.
   *
   * @par Route handlers
   * Rix accepts handler callables with these signatures:
   *
   * - handler()
   * - handler(Request &)
   * - handler(Request &, Response &)
   *
   * Handlers may return supported response values
   * or return void.
   *
   * @par Supported response values
   * The handler adapter supports:
   * - rix::Response
   * - vix::http::Response
   * - rix::Json
   * - Values convertible to std::string_view
   *
   * A void handler returns the Response instance
   * prepared by the adapter.
   *
   * @par Route groups
   * App::Group allows related routes to be registered
   * using a shared prefix and middleware collection.
   *
   * @par Execution
   * run() starts HTTP serving.
   * run_https() starts HTTPS serving.
   *
   * Both operations return a vix::Result<ServerStats>.
   *
   * @par Lifecycle
   * App is non-copyable.
   *
   * The application must remain alive while its server
   * is executing handlers that access application state.
   *
   * @par Thread safety
   * The implementation maintains a mutex for coordinating
   * application state.
   *
   * This does not imply that arbitrary simultaneous
   * configuration or lifecycle operations are supported.
   *
   * User-defined handlers and middleware must manage
   * their own shared mutable state safely.
   *
   * @par Example
   * @code{.cpp}
   * rix::App app;
   *
   * app.get("/hello", []()
   * {
   *   return "Hello from Rix";
   * });
   *
   * auto result = app.run(8080);
   *
   * if (!result)
   * {
   *   // Handle server failure.
   * }
   * @endcode
   *
   * @see Group
   * @see Middleware
   * @see Request
   * @see Response
   * @see ConcurrentServerConfig
   */
  class App final
  {
    /**
     * @brief Normalized route-handler callable type.
     *
     * @details
     * All supported application handler signatures
     * are adapted to this internal representation.
     */
    using WebHandler =
        std::function<Response(Request &)>;

  public:
    /**
     * @brief Registration handle for a group of routes.
     *
     * @details
     * Group provides a convenient interface for registering
     * routes sharing a common path prefix and middleware.
     *
     * Groups may be nested through group().
     *
     * A Group is a registration handle rather than an
     * independently running application or server.
     *
     * @par Ownership and lifetime
     * Group stores a non-owning pointer to its App.
     *
     * The owning App must remain alive while the Group
     * handle is used.
     *
     * Each registered route receives its own copied
     * registration configuration, including the effective
     * prefix and middleware.
     *
     * Destroying the Group handle does not invalidate
     * routes that were already registered.
     *
     * @par Copying
     * Group supports copy and move construction and
     * assignment.
     *
     * Copies represent registration handles with their
     * own stored prefix and middleware collections,
     * referring to the same App.
     *
     * @par Example
     * @code{.cpp}
     * auto api = app.group("/api");
     *
     * api.get("/users", []()
     * {
     *   return "Users";
     * });
     *
     * api.post("/users", []()
     * {
     *   return "Create user";
     * });
     * @endcode
     *
     * @warning
     * Group does not extend the lifetime of App.
     *
     * @see App::group()
     * @see use()
     */
    class Group final
    {
    public:
      /// Copies a group registration handle.
      Group(const Group &) = default;

      /// Copies the registration state into this handle.
      Group &operator=(const Group &) = default;

      /// Moves a group registration handle.
      Group(Group &&) noexcept = default;

      /// Move-assigns a group registration handle.
      Group &operator=(Group &&) noexcept = default;

      /**
       * @brief Adds middleware to this group's configuration.
       *
       * @details
       * Adds a middleware callback to the collection
       * associated with this group handle.
       *
       * Routes registered through the group use
       * the effective middleware configuration.
       *
       * Already registered routes do not depend on
       * subsequent mutations of the Group handle.
       *
       * @param middleware
       *   Middleware callback to register.
       *
       * @return
       *   Reference to this Group.
       *
       * @see Middleware
       */
      Group &use(Middleware middleware);

      /**
       * @brief Creates a nested route-group handle.
       *
       * @details
       * Creates a new registration handle using
       * the current group's prefix and middleware
       * configuration together with a nested prefix.
       *
       * @param prefix
       *   Path prefix for the nested group.
       *
       * @return
       *   A new Group registration handle.
       *
       * @see App::group()
       */
      [[nodiscard]]
      Group group(std::string prefix) const;

      /**
       * @brief Registers a GET route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       *
       * @see App::get()
       */
      template <class F, class... M>
      Group &get(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "GET",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a POST route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       *
       * @see App::post()
       */
      template <class F, class... M>
      Group &post(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "POST",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a HEAD route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       */
      template <class F, class... M>
      Group &head(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "HEAD",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a PATCH route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       */
      template <class F, class... M>
      Group &patch(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "PATCH",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a PUT route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       */
      template <class F, class... M>
      Group &put(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "PUT",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a DELETE route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       */
      template <class F, class... M>
      Group &del(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "DELETE",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers an OPTIONS route in this group.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       */
      template <class F, class... M>
      Group &options(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "OPTIONS",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...});
      }

      /**
       * @brief Registers a streaming POST route in this group.
       *
       * @details
       * Registers a POST handler with streaming enabled.
       *
       * The associated Request can access the streaming
       * exchange through its streaming-body interface.
       *
       * @tparam F Handler callable type.
       * @tparam M Middleware callable types.
       *
       * @param path Route path within the group.
       * @param handler Request handler.
       * @param middleware Optional route middleware.
       *
       * @return Reference to this Group.
       *
       * @see Request::read_body()
       * @see Request::multipart()
       */
      template <class F, class... M>
      Group &stream_post(
          std::string path,
          F &&handler,
          M &&...middleware)
      {
        return add(
            "POST",
            std::move(path),
            App::adapt(std::forward<F>(handler)),
            {Middleware(std::forward<M>(middleware))...},
            true);
      }

    private:
      friend class App;

      /**
       * @brief Creates a group registration handle.
       *
       * @param app Application receiving route registrations.
       * @param prefix Group path prefix.
       * @param middleware Initial group middleware collection.
       */
      Group(
          App &app,
          std::string prefix,
          std::vector<Middleware> middleware)
          : app_(&app),
            prefix_(std::move(prefix)),
            middleware_(std::move(middleware))
      {
      }

      /**
       * @brief Registers a route using group configuration.
       *
       * @param method HTTP method.
       * @param path Route path.
       * @param handler Adapted handler.
       * @param middleware Route-specific middleware.
       * @param streaming Whether streaming is enabled.
       *
       * @return Reference to this Group.
       */
      Group &add(
          std::string method,
          std::string path,
          WebHandler handler,
          std::vector<Middleware> middleware,
          bool streaming = false);

      /// Non-owning pointer to the parent application.
      App *app_;

      /// Path prefix associated with this group.
      std::string prefix_;

      /// Middleware registered on this group handle.
      std::vector<Middleware> middleware_;
    };

    /**
     * @brief Constructs an application with server configuration.
     *
     * @details
     * Stores the supplied concurrent server configuration
     * for use when HTTP or HTTPS serving is started.
     *
     * @param config
     *   Server configuration. Defaults to
     *   ConcurrentServerConfig{}.
     *
     * @note
     * Constructing App does not open a listening socket.
     */
    explicit App(ConcurrentServerConfig config = {})
        : config_(std::move(config))
    {
    }

    /// Application copying is disabled.
    App(const App &) = delete;

    /// Application copy assignment is disabled.
    App &operator=(const App &) = delete;

    /**
     * @brief Registers application-wide middleware.
     *
     * @details
     * Adds middleware to the application's global
     * middleware collection.
     *
     * Global middleware participates in the request
     * processing of registered routes.
     *
     * @param middleware Middleware callback to register.
     *
     * @return Reference to this App.
     *
     * @throws std::invalid_argument
     *   If the middleware callback is empty.
     *
     * @note
     * The published implementation rejects modification
     * of middleware while the application is running.
     *
     * @see Middleware
     * @see Next
     */
    App &use(Middleware middleware);

    /**
     * @brief Registers a handler for an error category.
     *
     * @details
     * Associates an ErrorHandler with the supplied
     * ErrorKind.
     *
     * The handler can use error context information
     * to construct an application-specific HTTP response.
     *
     * @param kind Error category to configure.
     * @param handler Error callback to register.
     *
     * @return Reference to this App.
     *
     * @warning
     * Application error handlers must not expose
     * sensitive internal exception information.
     *
     * @see ErrorKind
     * @see ErrorHandler
     * @see ErrorContext
     */
    App &on_error(
        ErrorKind kind,
        ErrorHandler handler);

    /**
     * @brief Creates an application route-group handle.
     *
     * @details
     * Returns a Group associated with this App.
     *
     * Routes registered through the returned handle
     * use its configured prefix and middleware.
     *
     * @param prefix Group path prefix.
     *
     * @return A Group registration handle.
     *
     * @par Example
     * @code{.cpp}
     * auto api = app.group("/api");
     *
     * api.get("/health", []()
     * {
     *   return "OK";
     * });
     * @endcode
     *
     * @warning
     * This App must outlive the Group handle.
     *
     * @see Group
     */
    [[nodiscard]]
    Group group(std::string prefix);

    /**
     * @brief Registers a GET route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     *
     * @par Example
     * @code{.cpp}
     * app.get("/hello", []()
     * {
     *   return "Hello";
     * });
     * @endcode
     */
    template <class F, class... M>
    App &get(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "GET",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a POST route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &post(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "POST",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a HEAD route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &head(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "HEAD",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a PATCH route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &patch(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "PATCH",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a PUT route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &put(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "PUT",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a DELETE route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &del(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "DELETE",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers an OPTIONS route.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     */
    template <class F, class... M>
    App &options(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "OPTIONS",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...});
    }

    /**
     * @brief Registers a streaming POST route.
     *
     * @details
     * Registers a POST route with streaming enabled.
     *
     * Streaming handlers can consume the request body
     * incrementally through Request's streaming API.
     *
     * @tparam F Handler callable type.
     * @tparam M Middleware callable types.
     *
     * @param path Route path pattern.
     * @param handler Request handler.
     * @param middleware Optional route middleware.
     *
     * @return Reference to this App.
     *
     * @see Request::read_body()
     * @see Request::save_to()
     * @see Request::multipart()
     */
    template <class F, class... M>
    App &stream_post(
        std::string path,
        F &&handler,
        M &&...middleware)
    {
      return add(
          "POST",
          std::move(path),
          adapt(std::forward<F>(handler)),
          {Middleware(std::forward<M>(middleware))...},
          true);
    }

    /**
     * @brief Starts HTTP serving on the specified port.
     *
     * @details
     * Initializes the underlying concurrent HTTP server
     * and enters its request-processing loop.
     *
     * The server uses the configuration supplied when
     * this App was constructed, with the specified port.
     *
     * @param port TCP listening port.
     *
     * @return
     *   Server statistics after successful completion,
     *   or a Vix error if serving fails.
     *
     * @par Execution
     * This operation blocks the calling thread while
     * the serving loop is active.
     *
     * @par Lifecycle
     * The implementation rejects an attempt to start
     * an already running application.
     *
     * @note
     * Server configuration controls the listening
     * address, resource limits, and concurrency.
     *
     * @see run_https()
     * @see stop()
     */
    [[nodiscard]]
    vix::Result<ServerStats> run(
        std::uint16_t port);

    /**
     * @brief Starts HTTPS serving on the specified port.
     *
     * @details
     * Initializes the concurrent HTTPS server using
     * the supplied TLS configuration.
     *
     * HTTPS processing uses Vix TLS facilities and
     * the configured concurrent server resources.
     *
     * @param port TCP listening port.
     *
     * @param tls
     *   TLS server options used to establish secure
     *   connections.
     *
     * @return
     *   Server statistics after successful completion,
     *   or a Vix error if serving fails.
     *
     * @par Execution
     * This operation blocks the calling thread while
     * the HTTPS serving loop is active.
     *
     * @warning
     * HTTPS transport protection does not replace
     * application-level authentication or authorization.
     *
     * @see run()
     * @see stop()
     */
    [[nodiscard]]
    vix::Result<ServerStats> run_https(
        std::uint16_t port,
        vix::tls::TlsServerOptions tls);

    /**
     * @brief Requests application server shutdown.
     *
     * @details
     * Delegates shutdown to the active underlying
     * HTTP or HTTPS server.
     *
     * @param wait_ms
     *   Maximum shutdown wait duration in milliseconds.
     *   Defaults to 5000.
     *
     * @return
     *   Success when shutdown completes, or a Vix error
     *   when shutdown fails or remains incomplete.
     *
     * @note
     * Shutdown is cooperative. Active application
     * handlers may need to finish before completion.
     *
     * @see run()
     * @see run_https()
     */
    [[nodiscard]]
    vix::Result<void> stop(
        std::uint32_t wait_ms = 5000);

    /**
     * @brief Returns the active server's local endpoint.
     *
     * @details
     * Queries the listening endpoint of the currently
     * configured HTTP or HTTPS server.
     *
     * @return
     *   The local network endpoint on success,
     *   or a Vix error if unavailable.
     *
     * @note
     * The published implementation reports a
     * server-stopped error when App is not running.
     *
     * @see run()
     * @see run_https()
     */
    [[nodiscard]]
    vix::Result<vix::network::Endpoint>
    local_endpoint() const;

  private:
    /**
     * @brief Internal representation of a registered route.
     *
     * @details
     * Stores the HTTP method, route pattern, normalized
     * handler, route middleware, and streaming mode.
     */
    struct Route
    {
      /// HTTP method associated with the route.
      std::string method;

      /// Registered route path pattern.
      std::string pattern;

      /// Adapted request handler.
      WebHandler handler;

      /// Middleware associated with this route.
      std::vector<Middleware> middleware;

      /// Whether streaming request processing is enabled.
      bool streaming{};
    };

    /**
     * @brief Internal result of route selection.
     *
     * @details
     * Records the selected route and captured parameters.
     *
     * It also retains information about path matching
     * and methods associated with the matched path.
     */
    struct Selection
    {
      /// Route matching the requested method and path.
      const Route *route{};

      /// Parameters captured for the selected route.
      std::vector<std::pair<
          std::string, std::string>>
          params;

      /// Route associated with a matching path.
      const Route *path_route{};

      /// Parameters captured for the path match.
      std::vector<std::pair<
          std::string, std::string>>
          path_params;

      /// HTTP methods available for the matched path.
      std::vector<std::string> allowed_methods;
    };

    /**
     * @brief Adds a normalized route to the application.
     *
     * @param method HTTP method.
     * @param path Route path pattern.
     * @param handler Normalized route handler.
     * @param middleware Route middleware collection.
     * @param streaming Whether request streaming is enabled.
     *
     * @return Reference to this App.
     */
    App &add(
        std::string method,
        std::string path,
        WebHandler handler,
        std::vector<Middleware> middleware,
        bool streaming = false);

    /**
     * @brief Selects a route for an HTTP method and path.
     *
     * @param method Incoming HTTP method.
     * @param path Incoming request path.
     *
     * @return
     *   Route selection and associated matching metadata.
     */
    Selection select(
        std::string_view method,
        std::string_view path) const;

    /**
     * @brief Dispatches an HTTP request through application routing.
     *
     * @details
     * Selects an applicable route and coordinates its
     * request-processing middleware and handler.
     *
     * @param request Underlying Vix HTTP request.
     * @param stream Optional streaming exchange.
     *
     * @return Application HTTP response.
     */
    Response dispatch(
        const vix::http::Request &request,
        StreamExchange *stream = nullptr) const;

    /**
     * @brief Produces an application error response.
     *
     * @param request Underlying HTTP request.
     * @param params Associated route parameters.
     * @param context Error classification and diagnostics.
     *
     * @return Response representing the error.
     *
     * @see ErrorContext
     * @see on_error()
     */
    Response render_error(
        const vix::http::Request &request,
        const std::vector<std::pair<
            std::string, std::string>> &params,
        const ErrorContext &context) const;

    /**
     * @brief Processes an incoming HTTP streaming exchange.
     *
     * @details
     * Coordinates request processing and response delivery
     * through the associated StreamExchange.
     *
     * @param head Incoming HTTP request head.
     * @param exchange Active streaming exchange.
     *
     * @return Success or a Vix error.
     */
    vix::Result<void> handle_stream(
        const vix::http::StreamRequestHead &head,
        StreamExchange &exchange);

    /**
     * @brief Converts a handler return value into Response.
     *
     * @details
     * Converts supported response representations into
     * the standard Rix Response type.
     *
     * Supported types include Response, vix::http::Response,
     * Json, and values convertible to std::string_view.
     *
     * Unsupported types cause a compile-time error.
     *
     * @tparam T Handler return-value type.
     *
     * @param value Value to convert.
     *
     * @return Converted Response.
     *
     * @note
     * Json values are serialized using Response::json().
     * String-like values use Response::text().
     *
     * @see adapt()
     */
    template <class T>
    static Response convert(T &&value)
    {
      using U = std::remove_cvref_t<T>;

      if constexpr (std::is_same_v<U, Response>)
        return std::forward<T>(value);

      else if constexpr (
          std::is_same_v<U, vix::http::Response>)
        return Response{std::forward<T>(value)};

      else if constexpr (std::is_same_v<U, Json>)
      {
        Response result;
        result.json(value);
        return result;
      }

      else if constexpr (
          std::is_convertible_v<T, std::string_view>)
      {
        Response result;
        result.text(std::string_view(value));
        return result;
      }

      else
        static_assert(
            !sizeof(U),
            "unsupported Rix handler return type");
    }

    /**
     * @brief Adapts an application callable into WebHandler.
     *
     * @details
     * Normalizes supported user-defined handler signatures
     * into a callable receiving Request& and returning Response.
     *
     * Supported invocation forms are evaluated in this order:
     *
     * 1. handler(Request&, Response&)
     * 2. handler(Request&)
     * 3. handler()
     *
     * A handler returning void produces the Response object
     * prepared by the adapter.
     *
     * A non-void return value is processed by convert().
     *
     * @tparam F Application handler callable type.
     *
     * @param function Callable to adapt.
     *
     * @return Normalized WebHandler.
     *
     * @par Compile-time validation
     * Unsupported handler signatures and return types
     * produce compile-time errors.
     *
     * @note
     * For non-void handlers, the returned value determines
     * the converted response. The separately supplied
     * Response parameter is not automatically merged
     * into that value.
     *
     * @see WebHandler
     * @see convert()
     */
    template <class F>
    static WebHandler adapt(F &&function)
    {
      return [fn = std::forward<F>(function)](Request &request) mutable
      {
        Response response;

        if constexpr (
            std::is_invocable_v<
                F &, Request &, Response &>)
        {
          if constexpr (
              std::is_void_v<
                  std::invoke_result_t<
                      F &, Request &, Response &>>)
          {
            std::invoke(fn, request, response);
            return response;
          }
          else
          {
            return convert(
                std::invoke(fn, request, response));
          }
        }

        else if constexpr (
            std::is_invocable_v<F &, Request &>)
        {
          if constexpr (
              std::is_void_v<
                  std::invoke_result_t<F &, Request &>>)
          {
            std::invoke(fn, request);
            return response;
          }
          else
          {
            return convert(
                std::invoke(fn, request));
          }
        }

        else if constexpr (std::is_invocable_v<F &>)
        {
          if constexpr (
              std::is_void_v<
                  std::invoke_result_t<F &>>)
          {
            std::invoke(fn);
            return response;
          }
          else
          {
            return convert(std::invoke(fn));
          }
        }

        else
        {
          static_assert(
              !sizeof(F),
              "handler must accept (), (Request), or "
              "(Request, Response)");
        }
      };
    }

    /// Configuration used by the underlying concurrent server.
    ConcurrentServerConfig config_;

    /// Registered application routes.
    std::vector<Route> routes_;

    /// Application-wide middleware collection.
    std::vector<Middleware> middleware_;

    /**
     * @brief Error handlers indexed by error category.
     *
     * The array contains one slot for each currently
     * defined ErrorKind category.
     */
    std::array<ErrorHandler, 4> error_handlers_{};

    /// Mutex coordinating application lifecycle state.
    mutable std::mutex mutex_;

    /**
     * @brief Shutdown operation associated with the active server.
     */
    std::function<vix::Result<void>(
        std::uint32_t)>
        stop_server_;

    /**
     * @brief Endpoint query associated with the active server.
     */
    std::function<vix::Result<
        vix::network::Endpoint>()>
        endpoint_server_;

    /// Indicates whether the application is serving requests.
    bool running_{};
  };

} // namespace rix

#endif // RIX_ROUTER_HPP
