#if !defined(RIX_SERVER_HPP)
#define RIX_SERVER_HPP

/**
 * @file Server.hpp
 * @brief HTTP server configuration, execution, concurrency,
 *        lifecycle management, and runtime statistics for Rix.
 *
 * @details
 * Defines the foundational interfaces for running HTTP servers
 * using the Vix Networking, HTTP, and Concurrency components.
 *
 * This header provides:
 * - Error identities for server operations.
 * - ServerConfig for basic network and HTTP configuration.
 * - Handler and ConcurrentHandler callback types.
 * - HttpServer for sequential request processing.
 * - ConcurrentServerConfig for bounded concurrency.
 * - ServerLifecycle for server state representation.
 * - ServerStats for runtime observations.
 * - HttpConcurrentServer for concurrent HTTP processing.
 *
 * @par Server models
 * Rix exposes two HTTP execution models.
 *
 * HttpServer processes one request-response exchange per call
 * to serve_one(). It is sequential and thread-affine.
 *
 * HttpConcurrentServer supports multiple active connections
 * using bounded Vix Concurrency execution resources.
 *
 * @par Resource management
 * Both models use explicit HTTP limits and network operation
 * deadlines.
 *
 * The concurrent server additionally manages connection
 * admission, handler worker capacity, pending work, and
 * logical message reservations.
 *
 * @par Cancellation and shutdown
 * Network operations support cancellation and deadlines.
 *
 * Concurrent shutdown is cooperative. An application handler
 * that does not respond to cancellation may delay completion.
 *
 * @par Error handling
 * Server operations return vix::Result<T> to represent
 * successful results or errors.
 *
 * Server-specific error identities belong to the
 * "rix.server" error domain.
 *
 * @par Security
 * HTTP transport does not provide encryption.
 *
 * Applications requiring TLS-protected connections should
 * use the HTTPS server interfaces.
 *
 * @see HttpServer
 * @see HttpConcurrentServer
 * @see ServerConfig
 * @see ConcurrentServerConfig
 * @see ServerStats
 */

#include <vix/Cancellation.hpp>
#include <vix/Error.hpp>
#include <vix/Result.hpp>
#include <vix/http/Http.hpp>
#include <vix/network/Provider.hpp>

#include <rix/Stream.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace rix
{
  /**
   * @brief Error identity for invalid server configuration.
   *
   * @details
   * Identifies a server configuration that cannot be accepted.
   *
   * Examples include invalid network settings, unsupported
   * timeout values, incompatible HTTP message limits,
   * or invalid concurrency capacities.
   *
   * Domain: "rix.server".
   * Identity value: 1.
   *
   * @see ServerConfig
   * @see ConcurrentServerConfig
   */
  inline constexpr auto invalid_configuration =
      vix::ErrorIdentity::define<"rix.server">(1);

  /**
   * @brief Error identity for an unavailable or stopped server.
   *
   * @details
   * Identifies an operation that cannot proceed because
   * the associated server is closed, stopping, or otherwise
   * unavailable for the requested operation.
   *
   * Domain: "rix.server".
   * Identity value: 2.
   */
  inline constexpr auto server_stopped =
      vix::ErrorIdentity::define<"rix.server">(2);

  /**
   * @brief Error identity for a cancelled server operation.
   *
   * @details
   * Identifies cancellation observed during server
   * request processing or network operations.
   *
   * Cancellation may originate from an explicit
   * cancellation request or server shutdown.
   *
   * Domain: "rix.server".
   * Identity value: 3.
   *
   * @note
   * Cancellation is distinct from an operation deadline
   * expiring or an unrelated I/O failure.
   */
  inline constexpr auto operation_cancelled =
      vix::ErrorIdentity::define<"rix.server">(3);

  /**
   * @brief Error identity for an invalid server handler.
   *
   * @details
   * Identifies a request-processing handler that cannot
   * be used, including an empty std::function.
   *
   * Domain: "rix.server".
   * Identity value: 4.
   *
   * @see Handler
   * @see ConcurrentHandler
   */
  inline constexpr auto invalid_handler =
      vix::ErrorIdentity::define<"rix.server">(4);

  /**
   * @brief Error identity for incomplete server shutdown.
   *
   * @details
   * Identifies a shutdown operation that has not completed
   * within the requested waiting period.
   *
   * A timed-out shutdown does not imply that all server
   * resources have been released.
   *
   * Domain: "rix.server".
   * Identity value: 5.
   *
   * @see HttpConcurrentServer::stop()
   * @see HttpConcurrentServer::stop_gracefully()
   */
  inline constexpr auto shutdown_incomplete =
      vix::ErrorIdentity::define<"rix.server">(5);

  /**
   * @brief Error identity for repeated server execution.
   *
   * @details
   * Identifies an attempt to start a serving loop that
   * has already been started on the same server instance.
   *
   * Domain: "rix.server".
   * Identity value: 6.
   *
   * @see HttpConcurrentServer::serve()
   */
  inline constexpr auto server_already_running =
      vix::ErrorIdentity::define<"rix.server">(6);

  /**
   * @brief Configures basic HTTP server network operations.
   *
   * @details
   * ServerConfig defines the listening endpoint, connection
   * backlog, operation timeout, and HTTP message limits.
   *
   * It is used by HttpServer and inherited by
   * ConcurrentServerConfig.
   *
   * @par Default configuration
   * - Bind address: 127.0.0.1.
   * - Port: 0, requesting an OS-assigned port.
   * - Listen backlog: 128.
   * - Operation timeout: 5000 milliseconds.
   * - HTTP limits: default vix::http::Limits.
   *
   * @par Address binding
   * The bind address must be a numeric IPv4 or IPv6 address.
   *
   * The loopback default restricts the listening endpoint
   * to the local host rather than exposing the server
   * through an external network interface.
   *
   * @par Operation deadlines
   * The timeout bounds HTTP exchange operations.
   *
   * The supported configuration range is 1 through
   * 30000 milliseconds.
   *
   * @par HTTP limits
   * Message limits are checked against the supported
   * bounds and relationships of Vix HTTP.
   *
   * @par Example
   * @code{.cpp}
   * rix::ServerConfig config;
   *
   * config.bind_address = "127.0.0.1";
   * config.port = 8080;
   * config.backlog = 128;
   * config.operation_timeout_ms = 5000;
   * @endcode
   *
   * @warning
   * Binding to a non-loopback address may expose the
   * server to other machines.
   *
   * Applications must configure appropriate network
   * security and access controls.
   *
   * @see HttpServer
   * @see ConcurrentServerConfig
   */
  struct ServerConfig
  {
    /**
     * @brief Numeric IP address used for TCP listening.
     *
     * @details
     * Defines the local network address to which the
     * server attempts to bind.
     *
     * The address must be a numeric IPv4 or IPv6 address.
     *
     * Defaults to "127.0.0.1".
     *
     * @note
     * The default address is an IPv4 loopback address.
     *
     * @warning
     * A wildcard address can make the service reachable
     * through external network interfaces.
     */
    std::string bind_address{"127.0.0.1"};

    /**
     * @brief TCP port used by the listening endpoint.
     *
     * @details
     * Specifies the network port on which the server
     * accepts incoming connections.
     *
     * A value of zero requests a port selected by
     * the operating system.
     *
     * Defaults to zero.
     *
     * @see HttpServer::local_endpoint()
     * @see HttpConcurrentServer::local_endpoint()
     */
    std::uint16_t port{0};

    /**
     * @brief Requested TCP listening backlog.
     *
     * @details
     * Configures the backlog supplied when the TCP
     * listener is created.
     *
     * The backlog is associated with pending connection
     * admission at the operating-system level.
     *
     * It is not the maximum number of application
     * handlers executing concurrently.
     *
     * Defaults to 128.
     *
     * @pre
     * The configured value must be greater than zero.
     *
     * @note
     * The operating system may impose its own limits
     * on the effective listening backlog.
     */
    std::uint32_t backlog{128};

    /**
     * @brief Timeout for HTTP exchange operations.
     *
     * @details
     * Establishes a finite deadline for the server's
     * request-processing exchange.
     *
     * The timeout is expressed in milliseconds.
     *
     * Supported values range from 1 to 30000.
     *
     * Defaults to 5000 milliseconds.
     *
     * @note
     * In persistent sessions, subsequent exchanges
     * use their own operation deadlines.
     *
     * This option is distinct from the keep-alive
     * idle timeout.
     *
     * @see ConcurrentServerConfig::idle_timeout_ms
     */
    std::uint32_t operation_timeout_ms{5000};

    /**
     * @brief HTTP message parsing and serialization limits.
     *
     * @details
     * Controls the limits used by Vix HTTP when
     * processing requests and responses.
     *
     * These limits include restrictions on message
     * bodies, headers, and aggregate message sizes.
     *
     * Defaults to vix::http::Limits{}.
     *
     * @note
     * Rix validates configured limits against the
     * supported Vix HTTP bounds.
     *
     * Invalid or incompatible limits cause server
     * initialization to fail.
     */
    vix::http::Limits limits{};
  };

  /**
   * @brief Callback type for processing one HTTP request.
   *
   * @details
   * Handler receives a const reference to a Vix HTTP
   * request and produces an HTTP response result.
   *
   * The handler must not modify the supplied request
   * through the provided reference.
   *
   * @par Parameters
   * - request: Borrowed reference to the HTTP request.
   *
   * @par Return value
   * A vix::Result containing an HTTP response on success,
   * or a Vix error on failure.
   *
   * @par Lifetime
   * The request reference is valid during the handler
   * invocation and must not be retained beyond the
   * lifetime of the underlying request.
   *
   * @par Example
   * @code{.cpp}
   * rix::Handler handler =
   *     [](const vix::http::Request &request)
   *         -> vix::Result<vix::http::Response>
   * {
   *   vix::http::Response response;
   *   response.status_code = 200;
   *   return response;
   * };
   * @endcode
   *
   * @note
   * Handler does not directly receive a cancellation token.
   *
   * @see ConcurrentHandler
   * @see HttpServer::serve_one()
   */
  using Handler =
      std::function<vix::Result<vix::http::Response>(
          const vix::http::Request &)>;

  /**
   * @brief Cancellation-aware HTTP request handler.
   *
   * @details
   * ConcurrentHandler extends the standard Handler
   * interface with a Vix CancellationToken.
   *
   * The token allows an application to cooperate with
   * request cancellation and server shutdown.
   *
   * @par Parameters
   * - request: Borrowed HTTP request reference.
   * - cancellation: Cancellation token for the handler.
   *
   * @par Return value
   * A vix::Result containing an HTTP response or an error.
   *
   * @par Execution
   * Concurrent handlers execute through the server's
   * bounded Vix Concurrency resources.
   *
   * Multiple handler invocations may be active at the
   * same time.
   *
   * @warning
   * Cancellation does not forcibly interrupt arbitrary
   * application code.
   *
   * Handlers must observe cancellation where appropriate
   * and synchronize access to shared mutable state.
   *
   * @see Handler
   * @see HttpConcurrentServer
   */
  using ConcurrentHandler =
      std::function<vix::Result<vix::http::Response>(
          const vix::http::Request &,
          vix::CancellationToken)>;

  /**
   * @brief Sequential HTTP server processing one exchange at a time.
   *
   * @details
   * HttpServer provides an explicit interface for accepting
   * and processing individual HTTP request-response exchanges.
   *
   * Each call to serve_one() accepts a connection, receives
   * one HTTP request, invokes the supplied handler, sends
   * the resulting response, and closes the session.
   *
   * @par Execution model
   * HttpServer is sequential and thread-affine.
   *
   * Creation, request processing, and shutdown must occur
   * on the same thread.
   *
   * It does not maintain a concurrent handler worker pool.
   *
   * @par Resource ownership
   * The server owns:
   * - A Vix network provider.
   * - A TCP listener.
   * - The server configuration.
   *
   * Copy construction and assignment are disabled.
   *
   * Move construction transfers resource ownership,
   * leaving the original object inactive.
   *
   * @par Shutdown
   * close() explicitly closes the listener and shuts
   * down the network provider.
   *
   * The destructor attempts cleanup when the server
   * remains active.
   *
   * @par Example
   * @code{.cpp}
   * rix::ServerConfig config;
   * config.port = 8080;
   *
   * auto started = rix::HttpServer::start(config);
   *
   * if (started)
   * {
   *   auto server = started.take();
   *
   *   // Process requests through serve_one().
   *   // Call close() when the server is no longer needed.
   * }
   * @endcode
   *
   * @warning
   * The sequential server is not suitable for processing
   * multiple request handlers concurrently.
   *
   * Use HttpConcurrentServer when bounded concurrent
   * request processing is required.
   *
   * @see HttpConcurrentServer
   * @see ServerConfig
   */
  class HttpServer final
  {
  public:
    /**
     * @brief Creates and starts a sequential HTTP server.
     *
     * @details
     * Validates the supplied configuration and initializes
     * the TCP listener and network provider.
     *
     * A successful result contains an active server ready
     * to process exchanges through serve_one().
     *
     * The function does not enter a continuous serving loop.
     *
     * @param config
     *   Network and HTTP configuration.
     *
     * @return
     *   An initialized HttpServer on success,
     *   or a Vix error on failure.
     *
     * @par Failure conditions
     * Initialization may fail because of invalid configuration,
     * unavailable network resources, or a failed listener bind.
     *
     * @see serve_one()
     * @see local_endpoint()
     */
    static vix::Result<HttpServer> start(ServerConfig);

    /**
     * @brief Transfers HTTP server resource ownership.
     *
     * @details
     * Moves the network provider, listener, and
     * configuration from another HttpServer.
     *
     * The source object is marked inactive.
     *
     * @param other
     *   Source server whose resources are transferred.
     *
     * @note
     * This constructor is noexcept.
     */
    HttpServer(HttpServer &&other) noexcept;

    /// Copy construction is disabled.
    HttpServer(const HttpServer &) = delete;

    /// Copy assignment is disabled.
    HttpServer &operator=(const HttpServer &) = delete;

    /// Move assignment is disabled.
    HttpServer &operator=(HttpServer &&) = delete;

    /**
     * @brief Destroys the sequential HTTP server.
     *
     * @details
     * Attempts to close the owned resources if the
     * server remains active.
     *
     * Cleanup errors are not returned by the destructor.
     *
     * @note
     * Use close() when shutdown failures must be observed.
     *
     * @see close()
     */
    ~HttpServer();

    /**
     * @brief Returns the listening endpoint.
     *
     * @details
     * Queries the local endpoint bound by the TCP listener.
     *
     * This is useful when ServerConfig::port is zero
     * and the operating system selects the actual port.
     *
     * @return
     *   The bound endpoint on success, or a Vix error.
     *
     * @par Error conditions
     * A closed server returns server_stopped.
     *
     * @see start()
     */
    [[nodiscard]]
    vix::Result<vix::network::Endpoint>
    local_endpoint() const;

    /**
     * @brief Accepts and processes one HTTP exchange.
     *
     * @details
     * Performs one request-response exchange using
     * the supplied Handler.
     *
     * Processing includes:
     * - Connection acceptance.
     * - Request reception.
     * - Handler invocation.
     * - Response transmission.
     * - Session closure.
     *
     * The exchange uses the configured HTTP limits
     * and operation deadline.
     *
     * @param handler
     *   Handler used to process the incoming request.
     *
     *   The handler is borrowed during the operation.
     *
     * @param cancellation
     *   Optional Vix cancellation token.
     *   Defaults to an empty token.
     *
     * @return
     *   Success after completing the exchange,
     *   or a Vix error on failure.
     *
     * @par Error conditions
     * The operation may fail when:
     * - The server has been closed.
     * - The handler is empty.
     * - Connection acceptance fails.
     * - Request reception fails.
     * - The handler returns an error.
     * - Response transmission fails.
     * - Cancellation or deadline expiration occurs.
     *
     * @note
     * A successful return represents one completed
     * exchange, not termination of the server itself.
     *
     * @warning
     * The handler and the server's resources must remain
     * valid throughout the operation.
     *
     * @see Handler
     * @see close()
     */
    [[nodiscard]]
    vix::Result<void> serve_one(
        const Handler &,
        vix::CancellationToken = {});

    /**
     * @brief Closes the sequential HTTP server.
     *
     * @details
     * Closes the TCP listener and shuts down the
     * associated network provider.
     *
     * On complete success, the server becomes inactive.
     *
     * Calling close() on an already inactive server
     * succeeds without repeating cleanup.
     *
     * @return
     *   Success when cleanup completes, or a Vix error
     *   if a resource cannot be closed.
     *
     * @note
     * A failed cleanup operation may leave the server
     * marked active. Callers must inspect the result.
     *
     * @see local_endpoint()
     * @see serve_one()
     */
    [[nodiscard]]
    vix::Result<void> close();

  private:
    /**
     * @brief Constructs a server from initialized resources.
     *
     * @details
     * Takes ownership of the network provider, listener,
     * and server configuration.
     */
    HttpServer(
        vix::network::Provider &&,
        vix::network::TcpListener &&,
        ServerConfig &&);

    /// Owned network provider.
    vix::network::Provider provider_;

    /// Owned TCP listener.
    vix::network::TcpListener listener_;

    /// HTTP server configuration.
    ServerConfig config_;

    /// Indicates whether the server remains active.
    bool active_{true};
  };

  /**
   * @brief Configures bounded concurrent HTTP server execution.
   *
   * @details
   * ConcurrentServerConfig extends ServerConfig with
   * concurrency, connection persistence, message reservation,
   * and streaming configuration.
   *
   * @par Bounded concurrency
   * The server limits the number of active connections,
   * handler workers, and pending handler operations.
   *
   * Connections are accounted for from admission until
   * retirement.
   *
   * In HTTPS configurations, this includes connections
   * still performing TLS handshakes.
   *
   * @par Message reservations
   * The server maintains a logical message capacity budget.
   *
   * For ordinary exchanges, each admitted connection reserves
   * capacity based on the Vix decoded-request and
   * serialized-response ceilings.
   *
   * The reservation is released when the connection retires.
   *
   * These reservations are accounting limits and do not
   * represent actual resident memory allocation.
   *
   * @par Persistent connections
   * Keep-alive is disabled by default.
   *
   * When enabled, a connection may process multiple
   * request-response exchanges, subject to request-count
   * and idle-timeout limits.
   *
   * @par Streaming
   * Streaming configuration applies to serve_stream().
   *
   * Streaming handlers process message bodies through
   * bounded chunks instead of requiring complete body
   * buffering by Rix.
   *
   * @par Example
   * @code{.cpp}
   * rix::ConcurrentServerConfig config;
   *
   * config.port = 8080;
   * config.max_active_connections = 64;
   * config.handler_workers = 4;
   * config.pending_handlers = 8;
   * config.keep_alive = true;
   * config.max_requests_per_connection = 100;
   * config.idle_timeout_ms = 5000;
   * @endcode
   *
   * @note
   * Resource settings limit Rix server operations.
   * They do not establish a fixed upper bound for
   * arbitrary allocations made by application handlers.
   *
   * @see ServerConfig
   * @see HttpConcurrentServer
   * @see ServerStats
   */
  struct ConcurrentServerConfig : ServerConfig
  {
    /**
     * @brief Maximum number of admitted active connections.
     *
     * @details
     * Limits the number of connections tracked by
     * the concurrent server.
     *
     * Accepted connections occupy capacity until retirement.
     *
     * HTTPS connections count toward this limit while
     * TLS negotiation is still pending.
     *
     * Supported values: 1 through 1024.
     *
     * Defaults to 32.
     *
     * @see ServerStats::active
     * @see ServerStats::peak_active
     */
    std::size_t max_active_connections{32};

    /**
     * @brief Number of Vix Concurrency handler workers.
     *
     * @details
     * Configures the worker capacity used for executing
     * application handlers.
     *
     * Supported values: 1 through 64.
     *
     * Defaults to 2.
     *
     * @note
     * Worker capacity and active connection capacity
     * represent different resource limits.
     *
     * @see pending_handlers
     */
    std::size_t handler_workers{2};

    /**
     * @brief Maximum additional queued handler operations.
     *
     * @details
     * Configures the capacity available for pending
     * application handler work.
     *
     * Supported values: 0 through 1024.
     *
     * Defaults to 2.
     *
     * A value of zero requests no additional pending
     * handler slots.
     *
     * @see handler_workers
     * @see ServerStats::pending_handlers
     */
    std::size_t pending_handlers{2};

    /**
     * @brief Aggregate logical message reservation budget.
     *
     * @details
     * Limits the total logical message capacity reserved
     * for admitted connections.
     *
     * For ordinary exchanges, each connection reserves
     * the sum of:
     * - The decoded-request message ceiling.
     * - The serialized-response message ceiling.
     *
     * Reservations are held until connection retirement.
     *
     * Streaming mode uses its corresponding reservation
     * policy and configured chunk capacity.
     *
     * A value of zero derives the default budget
     * from the maximum active connection count
     * and applicable message ceilings.
     *
     * Defaults to zero.
     *
     * @warning
     * Reserved message capacity is not equivalent to
     * committed memory, heap allocation, or process RSS.
     *
     * @see ServerStats::reserved_message_bytes
     * @see ServerStats::peak_reserved_message_bytes
     */
    std::size_t max_reserved_message_bytes{0};

    /**
     * @brief Enables persistent HTTP connections.
     *
     * @details
     * Controls whether an accepted connection may
     * process multiple request-response exchanges.
     *
     * When false, the default behavior is one exchange
     * per connection.
     *
     * When true, connection reuse is subject to the
     * maximum request count, idle timeout, and session
     * state.
     *
     * Defaults to false.
     *
     * @see max_requests_per_connection
     * @see idle_timeout_ms
     */
    bool keep_alive{false};

    /**
     * @brief Maximum requests permitted on one connection.
     *
     * @details
     * Limits the number of request-response exchanges
     * processed through a persistent connection.
     *
     * Supported values: 1 through 10000.
     *
     * Defaults to 100.
     *
     * @note
     * This setting controls request count per connection,
     * not the total number of requests processed by
     * the server.
     *
     * @see keep_alive
     */
    std::size_t max_requests_per_connection{100};

    /**
     * @brief Idle timeout between persistent exchanges.
     *
     * @details
     * Controls the timeout while waiting for the next
     * request on a reused connection.
     *
     * This value is separate from the request-exchange
     * operation timeout.
     *
     * Supported values: 1 through 30000 milliseconds.
     *
     * Defaults to 5000 milliseconds.
     *
     * @see keep_alive
     * @see operation_timeout_ms
     */
    std::uint32_t idle_timeout_ms{5000};

    /**
     * @brief Maximum streaming request-body size.
     *
     * @details
     * Configures the total request-body byte limit
     * used during streaming processing.
     *
     * Applies to serve_stream(), not ordinary
     * buffered serve() processing.
     *
     * Supported values: 1 byte through 1 GiB.
     *
     * Defaults to 67108864 bytes (64 MiB).
     *
     * @note
     * Streaming processes body data in chunks.
     * It does not require Rix to allocate a buffer
     * equal to the configured total body limit.
     *
     * @see stream_chunk_bytes
     */
    std::size_t max_stream_request_bytes{
        64 * 1024 * 1024};

    /**
     * @brief Maximum streaming response-body size.
     *
     * @details
     * Configures the total response-body byte limit
     * used during streaming processing.
     *
     * Supported values: 1 byte through 1 GiB.
     *
     * Defaults to 67108864 bytes (64 MiB).
     *
     * @note
     * The configured limit controls total streaming
     * response data, not individual chunk allocation.
     *
     * @see stream_chunk_bytes
     */
    std::size_t max_stream_response_bytes{
        64 * 1024 * 1024};

    /**
     * @brief Maximum size of an individual streaming chunk.
     *
     * @details
     * Configures the maximum chunk size used by
     * the streaming request and response interface.
     *
     * Supported values: 1 through 16384 bytes.
     *
     * Defaults to 16384 bytes (16 KiB).
     *
     * @warning
     * A smaller chunk size does not automatically
     * guarantee lower total application memory usage.
     *
     * @see max_stream_request_bytes
     * @see max_stream_response_bytes
     */
    std::size_t stream_chunk_bytes{16384};
  };

  /**
   * @brief Identifies the lifecycle state of a concurrent server.
   *
   * @details
   * ServerLifecycle describes the observable progression
   * of a concurrent server from initialization through
   * active serving and shutdown.
   *
   * Lifecycle transitions are maintained by the server's
   * internal execution and resource-management machinery.
   *
   * @note
   * A lifecycle snapshot may become outdated immediately
   * as concurrent operations progress.
   *
   * @see ServerStats::lifecycle
   * @see HttpConcurrentServer::stats()
   */
  enum class ServerLifecycle
  {
    /**
     * @brief Server initialized but not serving.
     *
     * The server is prepared for its first serving operation.
     */
    Ready,

    /**
     * @brief The server's request-processing loop is active.
     */
    Running,

    /**
     * @brief New connection admission has been stopped.
     *
     * Previously accepted work may still be active.
     */
    AdmissionClosed,

    /**
     * @brief The server is allowing accepted work to drain.
     *
     * This state can occur during graceful shutdown.
     */
    Draining,

    /**
     * @brief Cooperative cancellation has been requested.
     *
     * Active operations may still need to finish.
     */
    CancellationRequested,

    /**
     * @brief The server is retiring execution resources.
     *
     * Final resource cleanup is in progress.
     */
    Retiring,

    /**
     * @brief The server's serving lifecycle has finished.
     *
     * This state does not by itself indicate that
     * shutdown completed without a reported error.
     */
    Stopped,

    /**
     * @brief Shutdown has not completed within the wait period.
     *
     * The server may still own unfinished work.
     */
    IncompleteShutdown
  };

  /**
   * @brief Snapshot of concurrent HTTP server activity.
   *
   * @details
   * ServerStats contains lifecycle information, cumulative
   * operation counters, current resource usage, and
   * optional error diagnostics.
   *
   * The statistics distinguish accepted connections
   * from individual HTTP requests.
   *
   * A persistent connection may process several requests
   * before being retired.
   *
   * @par Connection counters
   * accepted, completed, failed, and cancelled describe
   * admitted connection lifecycles.
   *
   * @par Request counters
   * requests_received and requests_completed describe
   * individual HTTP request-response exchanges.
   *
   * @par Resource observations
   * Active connections, pending handlers, running handlers,
   * and message reservations expose the server's current
   * bounded resource usage.
   *
   * @par Thread safety
   * The concurrent core constructs statistics snapshots
   * using synchronization of its internal state.
   *
   * The returned value is a snapshot, not a live view.
   *
   * @par Example
   * @code{.cpp}
   * rix::ServerStats stats = server.stats();
   *
   * auto connections = stats.accepted;
   * auto requests = stats.requests_completed;
   * auto active = stats.active;
   * @endcode
   *
   * @note
   * Counters describe observed events and must not
   * necessarily be interpreted as mutually exclusive.
   *
   * @see ServerLifecycle
   * @see HttpConcurrentServer::stats()
   */
  struct ServerStats
  {
    /**
     * @brief Current lifecycle state.
     *
     * Defaults to ServerLifecycle::Ready.
     */
    ServerLifecycle lifecycle{ServerLifecycle::Ready};

    /**
     * @brief Total admitted TCP connections.
     *
     * Incremented when an accepted connection is
     * registered with the concurrent server.
     *
     * For HTTPS, this occurs before TLS negotiation
     * has necessarily completed.
     */
    std::uint64_t accepted{};

    /**
     * @brief Connections retired without a recorded failure.
     *
     * Counts admitted connections that complete their
     * lifecycle without a retirement error.
     *
     * This is not the number of HTTP responses.
     *
     * @see requests_completed
     */
    std::uint64_t completed{};

    /**
     * @brief Connections retired with non-cancellation errors.
     *
     * Includes failures occurring after admission,
     * such as failed TLS negotiation in HTTPS mode.
     *
     * Cancellation classified as operation_cancelled
     * is counted separately.
     *
     * @see cancelled
     */
    std::uint64_t failed{};

    /**
     * @brief Connections retired because of cancellation.
     *
     * Counts admitted sessions retired with the Rix
     * operation_cancelled error identity.
     */
    std::uint64_t cancelled{};

    /**
     * @brief Number of HTTP requests successfully received.
     *
     * Counts individual requests observed by the
     * request-processing machinery.
     */
    std::uint64_t requests_received{};

    /**
     * @brief Number of HTTP request exchanges completed.
     *
     * Incremented after successful response transmission
     * or completion of the streaming exchange.
     *
     * May be greater than completed when persistent
     * connections process multiple requests.
     */
    std::uint64_t requests_completed{};

    /**
     * @brief Number of TCP acceptance failures.
     *
     * Tracks failures encountered during connection
     * acceptance.
     *
     * TLS handshake failures after TCP admission
     * are accounted for as session failures rather
     * than ordinary TCP accept failures.
     */
    std::uint64_t accept_failures{};

    /**
     * @brief Number of rejected handler submissions.
     *
     * Counts failures to submit handler work to
     * the concurrency execution resources.
     */
    std::uint64_t handler_rejections{};

    /**
     * @brief Number of recognized resource-limit failures.
     *
     * Counts errors classified by the server as
     * resource-limit or capacity-related failures.
     *
     * This is not necessarily a count of all incoming
     * requests refused by the operating system.
     */
    std::uint64_t resource_limit_rejections{};

    /**
     * @brief Number of recognized deadline expirations.
     *
     * Counts errors classified as network timeout
     * or concurrency deadline expiration.
     */
    std::uint64_t deadline_expirations{};

    /**
     * @brief Number of currently active admitted connections.
     *
     * An active connection remains counted until retirement.
     */
    std::size_t active{};

    /**
     * @brief Highest observed active connection count.
     *
     * Records the peak number of simultaneously
     * admitted active connections.
     */
    std::size_t peak_active{};

    /**
     * @brief Connections currently negotiating TLS.
     *
     * Counts sessions in the TLS handshake phase.
     *
     * This value is relevant to HTTPS servers.
     * Ordinary HTTP servers do not perform TLS handshakes.
     */
    std::size_t pending_tls_handshakes{};

    /**
     * @brief Number of handlers currently pending execution.
     *
     * Represents accepted handler work that has not
     * started executing.
     */
    std::size_t pending_handlers{};

    /**
     * @brief Number of handlers currently executing.
     *
     * Represents application handler work in progress.
     */
    std::size_t running_handlers{};

    /**
     * @brief Current logical message capacity reservation.
     *
     * @details
     * Represents aggregate message capacity reserved for
     * active connections.
     *
     * This is an accounting quantity, not the number
     * of physically allocated bytes.
     *
     * @see peak_reserved_message_bytes
     */
    std::size_t reserved_message_bytes{};

    /**
     * @brief Peak logical message capacity reservation.
     *
     * @details
     * Highest observed aggregate reservation.
     *
     * This value must not be interpreted as process RSS
     * or actual heap memory usage.
     */
    std::size_t peak_reserved_message_bytes{};

    /**
     * @brief Most recently recorded server error.
     *
     * @details
     * Contains an optional Vix error recorded by the
     * concurrent server.
     *
     * An empty optional indicates that no error has
     * been recorded in the statistics snapshot.
     *
     * @note
     * A recorded error does not necessarily mean that
     * the entire server has stopped.
     */
    std::optional<vix::Error> last_error{};
  };

  namespace detail
  {
    /**
     * @brief Internal concurrent server execution core.
     *
     * @details
     * Coordinates admission, request processing,
     * handler execution, cancellation, statistics,
     * and resource cleanup.
     *
     * This is an implementation detail and not
     * part of the ordinary application API.
     *
     * @tparam Session HTTP session type.
     * @tparam Admission Connection admission type.
     */
    template <
        typename Session,
        typename Admission = Session>
    class ConcurrentCore;
  }

  /**
   * @brief Bounded concurrent HTTP server.
   *
   * @details
   * HttpConcurrentServer accepts and processes HTTP
   * connections using the Vix Networking, HTTP,
   * and Concurrency components.
   *
   * It supports:
   * - Bounded active connection admission.
   * - Worker-based handler execution.
   * - Bounded pending handler capacity.
   * - Optional persistent HTTP connections.
   * - Streaming request and response processing.
   * - Cooperative cancellation and shutdown.
   * - Runtime statistics.
   *
   * @par Execution model
   * The serving loop blocks its calling thread.
   *
   * Application handlers execute through the configured
   * Vix Concurrency execution resources.
   *
   * The serving loop can be started only once for
   * a server instance.
   *
   * @par Handler ownership
   * The server retains the handler used by the serving
   * loop for the lifetime required by accepted work.
   *
   * @par Shutdown
   * request_stop() requests cancellation without waiting.
   *
   * stop() requests cancellation and waits for completion.
   *
   * stop_gracefully() first allows accepted work to
   * finish during a grace period.
   *
   * A shutdown timeout retains ownership of unfinished
   * work so that shutdown can be retried.
   *
   * @par Object ownership
   * HttpConcurrentServer holds a shared pointer to its
   * internal concurrent execution core.
   *
   * Copying and assignment are disabled.
   * Move construction is supported.
   *
   * @par Thread safety
   * stop() may be invoked from another thread while
   * serve() is executing.
   *
   * This does not imply that arbitrary concurrent
   * operations on the same instance are safe.
   *
   * @warning
   * Cooperative cancellation cannot forcibly terminate
   * arbitrary application handler code.
   *
   * @see ConcurrentServerConfig
   * @see ServerStats
   * @see ServerLifecycle
   * @see HttpServer
   */
  class HttpConcurrentServer final
  {
  public:
    /**
     * @brief Creates a concurrent HTTP server.
     *
     * @details
     * Validates the supplied configuration and creates
     * the network listener, concurrency resources,
     * and internal server core.
     *
     * A successful result contains a server ready
     * to enter its serving loop.
     *
     * @param config
     *   Concurrent server settings and resource limits.
     *
     * @return
     *   An initialized HttpConcurrentServer on success,
     *   or a Vix error on failure.
     *
     * @par Failure conditions
     * Initialization may fail because of invalid
     * configuration, network errors, or insufficient
     * resources.
     *
     * @note
     * Creating the server does not itself enter
     * the blocking serve() loop.
     *
     * @see serve()
     * @see ConcurrentServerConfig
     */
    static vix::Result<HttpConcurrentServer> start(
        ConcurrentServerConfig);

    /**
     * @brief Move-constructs a concurrent HTTP server.
     *
     * @details
     * Transfers the internal shared core pointer
     * from another server wrapper.
     *
     * @note
     * A moved-from instance must not be used for
     * operations requiring its former core.
     */
    HttpConcurrentServer(
        HttpConcurrentServer &&) noexcept = default;

    /// Copy construction is disabled.
    HttpConcurrentServer(
        const HttpConcurrentServer &) = delete;

    /// Copy assignment is disabled.
    HttpConcurrentServer &operator=(
        const HttpConcurrentServer &) = delete;

    /// Move assignment is disabled.
    HttpConcurrentServer &operator=(
        HttpConcurrentServer &&) = delete;

    /**
     * @brief Destroys the concurrent server wrapper.
     *
     * @details
     * Releases this wrapper's shared ownership
     * of the concurrent server core.
     *
     * Active serving operations may retain ownership
     * until their work has retired.
     *
     * @note
     * Use the explicit shutdown methods to observe
     * cleanup completion and reported failures.
     *
     * @see stop()
     * @see stop_gracefully()
     */
    ~HttpConcurrentServer() = default;

    /**
     * @brief Returns the server's local listening endpoint.
     *
     * @details
     * Queries the local endpoint associated with
     * the concurrent TCP listener.
     *
     * @return
     *   The local endpoint on success, or a Vix error.
     *
     * @note
     * A server whose lifecycle has finished reports
     * the server-stopped error.
     *
     * @see start()
     */
    [[nodiscard]]
    vix::Result<vix::network::Endpoint>
    local_endpoint() const;

    /**
     * @brief Serves requests using a standard HTTP handler.
     *
     * @details
     * Adapts a standard Handler to the concurrent
     * execution interface and starts the serving loop.
     *
     * The standard handler receives an HTTP request
     * without an explicit cancellation-token parameter.
     *
     * @param handler
     *   Application handler for incoming HTTP requests.
     *
     * @return
     *   Final ServerStats on successful completion,
     *   or a Vix error on failure.
     *
     * @par Execution
     * The function blocks while serving and until
     * the server's shutdown process completes.
     *
     * @par Error conditions
     * An empty handler is rejected.
     *
     * A serving loop cannot be started a second time
     * after the server has already started one.
     *
     * @note
     * Use ConcurrentHandler when application code
     * needs access to a cancellation token.
     *
     * @see Handler
     * @see ConcurrentHandler
     * @see stop()
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve(Handler);

    /**
     * @brief Serves requests with cancellation-aware handlers.
     *
     * @details
     * Starts the concurrent serving loop using a handler
     * that receives both the request and a Vix
     * CancellationToken.
     *
     * The handler is retained by the internal core
     * for the duration of the serving operation.
     *
     * @param handler
     *   Cancellation-aware application handler.
     *
     * @return
     *   Final ServerStats on success, or a Vix error.
     *
     * @par Execution
     * The call blocks until shutdown and cleanup
     * have completed or an error is reported.
     *
     * @par Cancellation
     * The handler may observe cancellation requests
     * through its supplied token.
     *
     * @warning
     * Cancellation is cooperative and does not
     * forcibly terminate handler execution.
     *
     * @see ConcurrentHandler
     * @see request_stop()
     * @see stop_gracefully()
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve(ConcurrentHandler);

    /**
     * @brief Starts concurrent streaming HTTP processing.
     *
     * @details
     * Runs the server using StreamingHandler instead
     * of the ordinary buffered request handler interface.
     *
     * Streaming permits HTTP bodies to be processed
     * incrementally in bounded chunks.
     *
     * The operation uses the streaming limits configured
     * in ConcurrentServerConfig.
     *
     * @param handler
     *   Application streaming handler.
     *
     * @return
     *   Final ServerStats on successful completion,
     *   or a Vix error.
     *
     * @par Body handling
     * Streaming handlers manage body processing through
     * the provided streaming exchange.
     *
     * The handler must complete the response according
     * to the StreamExchange contract.
     *
     * @par Resource management
     * Streaming does not require Rix to allocate the
     * entire message body in memory.
     *
     * Configured total-body limits continue to apply.
     *
     * @note
     * A server can start only one serving loop.
     * Calling another serving method afterward is
     * not supported.
     *
     * @see StreamingHandler
     * @see ConcurrentServerConfig
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve_stream(
        StreamingHandler);

    /**
     * @brief Requests cooperative shutdown without waiting.
     *
     * @details
     * Closes connection admission and requests
     * cancellation of active server operations.
     *
     * The request is propagated to the server's
     * cancellation infrastructure and active work.
     *
     * The function does not wait for all accepted
     * operations to finish.
     *
     * @note
     * This operation is noexcept.
     *
     * @warning
     * Requesting cancellation does not guarantee
     * immediate termination of running handlers.
     *
     * @see stop()
     * @see stop_gracefully()
     */
    void request_stop() noexcept;

    /**
     * @brief Requests shutdown and waits for completion.
     *
     * @details
     * Requests cooperative cancellation of active
     * server operations and waits for the server
     * to finish its shutdown process.
     *
     * The wait is bounded by wait_ms.
     *
     * @param wait_ms
     *   Maximum shutdown wait duration in milliseconds.
     *   Defaults to 5000.
     *
     * @return
     *   Success when shutdown completes, or a Vix error.
     *
     * @par Timeout behavior
     * If shutdown remains unfinished after the wait,
     * the operation reports shutdown_incomplete.
     *
     * The internal core retains unfinished work,
     * allowing a subsequent shutdown attempt.
     *
     * @par Threading
     * This operation may be called from a different
     * thread while serve() is running.
     *
     * @warning
     * A timeout does not mean that the server has
     * completed cleanup.
     *
     * @see request_stop()
     * @see stop_gracefully()
     */
    [[nodiscard]]
    vix::Result<void> stop(
        std::uint32_t wait_ms = 5000);

    /**
     * @brief Performs graceful shutdown with bounded waiting.
     *
     * @details
     * Stops admitting new connections while allowing
     * already accepted operations to finish.
     *
     * The server waits up to grace_ms for accepted
     * work to drain naturally.
     *
     * If accepted work remains after the grace period,
     * cooperative cancellation is requested.
     *
     * The operation then waits for shutdown completion,
     * subject to wait_ms.
     *
     * @param grace_ms
     *   Grace period in milliseconds.
     *
     *   Supported range: 0 through 30000.
     *
     *   A zero grace period skips the draining wait.
     *
     * @param wait_ms
     *   Maximum duration of the subsequent shutdown
     *   completion wait, in milliseconds.
     *
     *   Defaults to 5000.
     *
     * @return
     *   Success when shutdown completes, or a Vix error.
     *
     * @par Timeout behavior
     * A shutdown timeout reports shutdown_incomplete.
     *
     * Unfinished operations remain owned by the
     * server infrastructure so shutdown can be retried.
     *
     * @note
     * The grace period and final wait are distinct
     * phases of the shutdown process.
     *
     * @warning
     * The grace period does not guarantee that
     * application handlers will complete.
     *
     * @see stop()
     * @see request_stop()
     * @see ServerLifecycle
     */
    [[nodiscard]]
    vix::Result<void> stop_gracefully(
        std::uint32_t grace_ms,
        std::uint32_t wait_ms = 5000);

    /**
     * @brief Returns a snapshot of server statistics.
     *
     * @details
     * Retrieves the current statistics maintained
     * by the internal concurrent core.
     *
     * The snapshot includes:
     * - Server lifecycle state.
     * - Connection and request counters.
     * - Handler activity.
     * - Resource reservations.
     * - Recorded error information.
     *
     * @return
     *   ServerStats containing the observed state.
     *
     * @par Thread safety
     * The internal core synchronizes statistics
     * collection with its execution state.
     *
     * @note
     * Statistics may change immediately after
     * the snapshot is returned.
     *
     * @see ServerStats
     * @see ServerLifecycle
     */
    [[nodiscard]]
    ServerStats stats() const;

  private:
    /**
     * @brief Constructs a server from an initialized core.
     *
     * @details
     * Takes shared ownership of the concurrent server
     * execution core.
     */
    explicit HttpConcurrentServer(
        std::shared_ptr<detail::ConcurrentCore<
            vix::http::PersistentServerSession>>);

    /**
     * @brief Shared ownership of the concurrent HTTP core.
     *
     * @details
     * The core manages admission, handler execution,
     * session lifetime, statistics, and shutdown.
     */
    std::shared_ptr<detail::ConcurrentCore<
        vix::http::PersistentServerSession>>
        core_;
  };

} // namespace rix

#endif // RIX_SERVER_HPP
