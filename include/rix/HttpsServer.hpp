#if !defined(RIX_HTTPS_SERVER_HPP)
#define RIX_HTTPS_SERVER_HPP

/**
 * @file HttpsServer.hpp
 * @brief HTTPS server interfaces for sequential and concurrent
 *        request processing in Rix.
 *
 * @details
 * Provides HTTPS server implementations built on the Vix
 * Networking, HTTP, TLS, and Concurrency components.
 *
 * HTTPS support is explicit and must be configured with
 * server-side TLS options.
 *
 * Two server models are available:
 *
 * - HttpsServer:
 *   Processes one HTTPS request-response exchange per call
 *   to serve_one().
 *
 * - HttpsConcurrentServer:
 *   Accepts multiple connections and dispatches request
 *   handlers through a bounded concurrent execution model.
 *
 * Both implementations use Vix TLS facilities for encrypted
 * communication and operate within the resource limits
 * supplied by their respective server configurations.
 *
 * @par TLS security
 * TLS configuration is established through
 * vix::tls::TlsServerOptions.
 *
 * The server must be configured with suitable TLS identity
 * material before accepting HTTPS connections.
 *
 * TLS encryption does not automatically provide application
 * authentication, authorization, or request validation.
 *
 * @par Resource management
 * Server resources are managed through C++ object lifetimes.
 * The sequential server provides explicit close() support.
 * The concurrent server provides cooperative shutdown and
 * bounded waiting through its stop operations.
 *
 * @see HttpsServer
 * @see HttpsConcurrentServer
 * @see ServerConfig
 * @see ConcurrentServerConfig
 */

#include <rix/Server.hpp>

#include <vix/http/Https.hpp>
#include <vix/tls/TlsConfig.hpp>

#include <cstdint>
#include <memory>

namespace rix
{
  /**
   * @brief Sequential HTTPS server for a single exchange at a time.
   *
   * @details
   * HttpsServer provides an HTTPS server interface using Vix's
   * TLS-enabled HTTP server composition.
   *
   * A server is created through start(), which validates the
   * supplied TLS configuration and opens a TCP listener.
   *
   * Each call to serve_one() accepts and processes one
   * HTTPS request-response exchange.
   *
   * The processing sequence consists of:
   *
   * 1. Accepting an incoming HTTPS connection.
   * 2. Performing the TLS handshake.
   * 3. Receiving an HTTP request.
   * 4. Invoking the application handler.
   * 5. Sending the handler's HTTP response.
   * 6. Closing the completed session.
   *
   * The call completes when the exchange succeeds or an
   * error prevents its completion.
   *
   * @par Execution model
   * HttpsServer is a sequential server interface.
   *
   * It does not provide an internal handler worker pool.
   * Applications requiring concurrent request processing
   * should use HttpsConcurrentServer.
   *
   * Concurrent calls to methods of the same HttpsServer
   * instance are not guaranteed to be safe.
   *
   * @par Ownership
   * The server owns its network provider, TCP listener,
   * server configuration, and TLS server configuration.
   *
   * Copy construction and assignment are disabled.
   * Move construction transfers ownership to a new object.
   *
   * @par Error handling
   * Operations return vix::Result<T> to represent either
   * successful completion or a Vix error.
   *
   * Callers should inspect the result before accessing
   * a returned value.
   *
   * @par Shutdown
   * close() releases the server's listening resources.
   * The destructor attempts cleanup if the server
   * remains active.
   *
   * @warning
   * The sequential interface is not a replacement for
   * a concurrent production server when multiple clients
   * must be processed simultaneously.
   *
   * @see HttpsConcurrentServer
   * @see ServerConfig
   * @see Handler
   */
  class HttpsServer final
  {
  public:
    /**
     * @brief Creates and starts a sequential HTTPS server.
     *
     * @details
     * Initializes the TLS server configuration and opens
     * a TCP listener using the supplied server settings.
     *
     * TLS configuration is validated before the listener
     * is opened.
     *
     * A successful result contains an active server ready
     * to accept HTTPS exchanges through serve_one().
     *
     * This operation does not itself start a continuous
     * request-processing loop.
     *
     * @param config
     *   Network binding, timeout, and HTTP resource limits.
     *
     * @param tls_options
     *   TLS server options used to establish the secure
     *   server configuration.
     *
     * @return
     *   A vix::Result containing an initialized HttpsServer
     *   on success, or a Vix error on failure.
     *
     * @par Possible failures
     * Initialization may fail because of invalid TLS
     * configuration, invalid server settings, or an
     * inability to create the listening resources.
     *
     * @note
     * A port value of zero in ServerConfig requests
     * an operating-system-assigned listening port.
     * The selected endpoint can be queried through
     * local_endpoint().
     *
     * @see serve_one()
     * @see local_endpoint()
     * @see ServerConfig
     */
    static vix::Result<HttpsServer> start(
        ServerConfig,
        vix::tls::TlsServerOptions);

    /**
     * @brief Transfers ownership from another HTTPS server.
     *
     * @details
     * Moves the network provider, listener, server
     * configuration, and TLS configuration from another
     * HttpsServer instance.
     *
     * The source object is marked inactive and no longer
     * owns the transferred active server resources.
     *
     * @param other
     *   Server instance from which ownership is transferred.
     *
     * @note
     * The move constructor is declared noexcept.
     *
     * @see close()
     */
    HttpsServer(HttpsServer &&other) noexcept;

    /**
     * @brief Disables copying of HTTPS server ownership.
     *
     * The underlying listener and network resources
     * cannot be duplicated through copy construction.
     */
    HttpsServer(const HttpsServer &) = delete;

    /**
     * @brief Disables copy assignment.
     *
     * Server resource ownership cannot be replaced
     * through copying.
     */
    HttpsServer &operator=(const HttpsServer &) = delete;

    /**
     * @brief Disables move assignment.
     *
     * Ownership can be transferred during construction,
     * but an existing HttpsServer cannot be replaced
     * through move assignment.
     */
    HttpsServer &operator=(HttpsServer &&) = delete;

    /**
     * @brief Destroys the HTTPS server.
     *
     * @details
     * If the server remains active, its destructor
     * attempts to close the owned listening resources.
     *
     * Cleanup errors cannot be reported through the
     * destructor's return value.
     *
     * @note
     * Applications requiring explicit shutdown error
     * handling should call close() before destruction.
     *
     * @see close()
     */
    ~HttpsServer();

    /**
     * @brief Returns the local endpoint of the HTTPS listener.
     *
     * @details
     * Queries the network endpoint associated with the
     * server's bound TCP listener.
     *
     * This is particularly useful when the server was
     * started with port zero and the operating system
     * selected an available port.
     *
     * @return
     *   The bound vix::network::Endpoint on success,
     *   or a Vix error if the endpoint cannot be obtained.
     *
     * @par Error conditions
     * Returns the Rix server_stopped error if the server
     * has been closed or is inactive.
     *
     * @see start()
     * @see close()
     */
    [[nodiscard]]
    vix::Result<vix::network::Endpoint>
    local_endpoint() const;

    /**
     * @brief Accepts and processes one HTTPS exchange.
     *
     * @details
     * Waits for an HTTPS connection, performs its TLS
     * handshake, receives a request, invokes the supplied
     * handler, and sends the resulting HTTP response.
     *
     * The exchange uses the operation timeout and HTTP
     * limits configured when the server was started.
     *
     * A successful operation completes the request-response
     * exchange and closes the associated session.
     *
     * This function does not automatically process
     * additional requests after the exchange completes.
     *
     * @param handler
     *   Application callback invoked with the received
     *   HTTP request.
     *
     *   The handler must produce a
     *   vix::Result<vix::http::Response>.
     *
     * @param cancellation
     *   Optional Vix cancellation token associated with
     *   the network operation.
     *
     *   An empty token is used by default.
     *
     * @return
     *   A successful vix::Result<void> when the exchange
     *   completes, or a Vix error if processing fails.
     *
     * @par Error conditions
     * Processing may fail when:
     * - The server is closed.
     * - The supplied handler is empty.
     * - Operation options cannot be established.
     * - TCP acceptance or TLS negotiation fails.
     * - Request reception or response transmission fails.
     * - The operation is cancelled or exceeds its deadline.
     * - The handler returns an error.
     *
     * @par Handler lifetime
     * The handler is supplied by const reference.
     * It must remain valid throughout the call.
     *
     * The request passed to the handler is owned by
     * the current exchange and must not be retained
     * through an invalid reference after processing.
     *
     * @warning
     * This operation processes one exchange synchronously
     * from the caller's perspective. A slow handler can
     * delay processing of subsequent connections.
     *
     * @see Handler
     * @see ServerConfig
     * @see close()
     */
    [[nodiscard]]
    vix::Result<void> serve_one(
        const Handler &,
        vix::CancellationToken = {});

    /**
     * @brief Closes the sequential HTTPS server.
     *
     * @details
     * Releases the TCP listener and shuts down the
     * associated network provider.
     *
     * After successful cleanup, the server is marked
     * inactive and cannot accept further exchanges.
     *
     * Calling close() on an already inactive server
     * succeeds without repeating resource cleanup.
     *
     * @return
     *   A successful vix::Result<void> when cleanup
     *   completes, or a Vix error if cleanup fails.
     *
     * @note
     * If cleanup fails, the implementation may retain
     * its active state. Callers must inspect the result
     * rather than assume shutdown completed.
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
     * Takes ownership of an existing network provider,
     * TCP listener, server configuration, and validated
     * TLS server configuration.
     *
     * This constructor is used internally by start().
     */
    HttpsServer(
        vix::network::Provider &&,
        vix::network::TcpListener &&,
        ServerConfig &&,
        vix::tls::TlsServerConfig &&);

    /// Network provider owned by the server.
    vix::network::Provider provider_;

    /// TCP listener used for incoming connections.
    vix::network::TcpListener listener_;

    /// Server settings and HTTP operation limits.
    ServerConfig config_;

    /// Validated TLS server configuration.
    vix::tls::TlsServerConfig tls_;

    /// Indicates whether server resources remain active.
    bool active_{true};
  };

  /**
   * @brief Concurrent HTTPS server with bounded resources.
   *
   * @details
   * HttpsConcurrentServer provides an HTTPS server interface
   * capable of processing multiple accepted connections
   * through a bounded concurrency model.
   *
   * It combines:
   * - TCP connection acceptance.
   * - TLS handshake processing.
   * - HTTP request-response sessions.
   * - Concurrent application handler execution.
   * - Resource admission limits.
   * - Cancellation and controlled shutdown.
   * - Runtime statistics.
   *
   * Unlike HttpsServer, this implementation supports
   * concurrent handling of multiple clients.
   *
   * @par TLS admission
   * Accepted TCP connections consume admission capacity
   * while TLS negotiation is still in progress.
   *
   * A connection does not need to complete its TLS
   * handshake before it contributes to the active
   * connection limit.
   *
   * This allows resource limits to account for clients
   * that are still negotiating secure connections.
   *
   * @par Handler execution
   * Application handlers execute using the bounded
   * Vix Concurrency execution resources configured
   * through ConcurrentServerConfig.
   *
   * The server retains ownership of registered handler
   * objects while the corresponding operations require them.
   *
   * @par Connection persistence
   * Persistent HTTP connections are optional.
   *
   * By default, keep-alive is disabled and connections
   * use a single request-response exchange.
   *
   * When explicitly enabled in ConcurrentServerConfig,
   * a connection may process multiple requests subject
   * to the configured request count and idle timeout.
   *
   * @par Resource limits
   * The server supports bounds on:
   * - Active connections.
   * - Handler worker resources.
   * - Pending handler work.
   * - Reserved logical message capacity.
   * - HTTP message sizes.
   * - Streaming request and response sizes.
   *
   * These limits are controlled through
   * ConcurrentServerConfig.
   *
   * @par Lifecycle
   * A server starts in a ready state.
   *
   * Its serve() or serve_stream() method starts the
   * serving loop and remains active until shutdown.
   *
   * The serving loop may only be started once for
   * each server instance.
   *
   * request_stop(), stop(), and stop_gracefully()
   * provide different shutdown behaviors.
   *
   * @par Ownership
   * The implementation uses shared ownership of an
   * internal concurrent server core.
   *
   * Copy operations are disabled, while move construction
   * is supported.
   *
   * @warning
   * Cooperative cancellation does not forcibly interrupt
   * arbitrary application code.
   *
   * Handlers already executing may need to finish before
   * the server can complete resource shutdown.
   *
   * @see ConcurrentServerConfig
   * @see ServerStats
   * @see ServerLifecycle
   * @see HttpsServer
   */
  class HttpsConcurrentServer final
  {
  public:
    /**
     * @brief Creates a concurrent HTTPS server.
     *
     * @details
     * Validates the TLS configuration and initializes
     * the internal concurrent server resources.
     *
     * The resulting server is ready to begin serving
     * connections through serve() or serve_stream().
     *
     * Creating the server does not itself enter the
     * blocking serving loop.
     *
     * @param config
     *   Concurrent server configuration, including
     *   network settings and resource limits.
     *
     * @param tls_options
     *   TLS options used to establish the server's
     *   secure identity and TLS configuration.
     *
     * @return
     *   A vix::Result containing an initialized
     *   HttpsConcurrentServer on success, or a
     *   Vix error on failure.
     *
     * @par Possible failures
     * Initialization may fail because of invalid TLS
     * settings, invalid resource limits, listener
     * initialization failures, or resource exhaustion.
     *
     * @see serve()
     * @see serve_stream()
     * @see ConcurrentServerConfig
     */
    static vix::Result<HttpsConcurrentServer> start(
        ConcurrentServerConfig,
        vix::tls::TlsServerOptions);

    /**
     * @brief Move-constructs a concurrent HTTPS server.
     *
     * @details
     * Transfers the shared pointer to the internal
     * concurrent server core.
     *
     * The source object becomes moved-from.
     *
     * @note
     * Methods requiring the internal core should not
     * be invoked on a moved-from instance.
     */
    HttpsConcurrentServer(
        HttpsConcurrentServer &&) noexcept = default;

    /**
     * @brief Disables copy construction.
     */
    HttpsConcurrentServer(
        const HttpsConcurrentServer &) = delete;

    /**
     * @brief Disables copy assignment.
     */
    HttpsConcurrentServer &operator=(
        const HttpsConcurrentServer &) = delete;

    /**
     * @brief Disables move assignment.
     */
    HttpsConcurrentServer &operator=(
        HttpsConcurrentServer &&) = delete;

    /**
     * @brief Destroys the concurrent server wrapper.
     *
     * @details
     * Releases this object's ownership of the internal
     * concurrent server core.
     *
     * The internal serving operation and active session
     * ownership determine when the underlying resources
     * can actually be released.
     *
     * @note
     * Applications should use the explicit shutdown
     * operations when they need to observe completion
     * or handle shutdown failures.
     *
     * @see stop()
     * @see stop_gracefully()
     */
    ~HttpsConcurrentServer() = default;

    /**
     * @brief Returns the bound HTTPS listening endpoint.
     *
     * @details
     * Queries the local endpoint associated with the
     * concurrent server's TCP listener.
     *
     * @return
     *   The bound endpoint on success, or a Vix error
     *   if it cannot be queried.
     *
     * @note
     * Querying the endpoint after the internal server
     * has finished returns a server-stopped error.
     *
     * @see start()
     */
    [[nodiscard]]
    vix::Result<vix::network::Endpoint>
    local_endpoint() const;

    /**
     * @brief Serves HTTPS requests using a standard handler.
     *
     * @details
     * Starts the concurrent serving loop and dispatches
     * received HTTP requests to the supplied handler.
     *
     * The standard Handler interface receives an HTTP
     * request and returns an HTTP response result.
     *
     * Internally, the handler is adapted to the
     * cancellation-aware concurrent handler interface.
     *
     * The handler object is retained by the server
     * for the duration required by its serving operations.
     *
     * @param handler
     *   Application request handler.
     *
     * @return
     *   ServerStats on successful completion, or a Vix
     *   error if the serving operation fails.
     *
     * @par Execution
     * The call blocks its caller while the serving loop
     * is active.
     *
     * Shutdown must be requested to finish the loop.
     *
     * @par Error conditions
     * An empty handler is rejected.
     *
     * The operation also rejects attempts to start a
     * serving loop more than once on the same server.
     *
     * @warning
     * The standard Handler interface does not directly
     * expose the per-request cancellation token.
     *
     * Use ConcurrentHandler if application logic needs
     * to observe cooperative cancellation.
     *
     * @see ConcurrentHandler
     * @see request_stop()
     * @see stop()
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve(Handler);

    /**
     * @brief Serves HTTPS requests with cancellation-aware handlers.
     *
     * @details
     * Starts the concurrent serving loop using handlers
     * that receive both the HTTP request and a Vix
     * cancellation token.
     *
     * The token allows application code to cooperate
     * with cancellation requests made during shutdown
     * or other cancellation conditions.
     *
     * The handler is owned by the server's concurrent
     * core while it is required for request processing.
     *
     * @param handler
     *   Cancellation-aware request handler.
     *
     * @return
     *   ServerStats on successful completion, or a Vix
     *   error if processing fails.
     *
     * @par Execution
     * The serving loop blocks the caller until its
     * shutdown and cleanup process completes.
     *
     * @note
     * Cancellation is cooperative. Application code
     * must respond appropriately to cancellation
     * rather than assume immediate termination.
     *
     * @see ConcurrentHandler
     * @see request_stop()
     * @see stop_gracefully()
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve(ConcurrentHandler);

    /**
     * @brief Serves HTTPS requests using streaming handlers.
     *
     * @details
     * Starts the concurrent server in streaming mode.
     *
     * Streaming handlers process HTTP message bodies
     * through bounded chunks rather than requiring
     * Rix to allocate complete bodies in memory.
     *
     * Streaming uses the request, response, and chunk
     * limits specified by ConcurrentServerConfig.
     *
     * This operation shares the concurrent server's
     * TLS negotiation, admission control, lifecycle,
     * and shutdown mechanisms.
     *
     * @param handler
     *   Application handler for streamed HTTP exchanges.
     *
     * @return
     *   ServerStats on successful completion, or a Vix
     *   error if the operation cannot complete.
     *
     * @par Resource management
     * Stream chunk sizes and total transferred body
     * sizes remain subject to the configured limits.
     *
     * Streaming does not imply unlimited data transfer
     * or unbounded memory usage.
     *
     * @note
     * Streaming mode must be selected when starting
     * the serving loop. The same server cannot start
     * another serving mode afterward.
     *
     * @see StreamingHandler
     * @see ConcurrentServerConfig
     */
    [[nodiscard]]
    vix::Result<ServerStats> serve_stream(StreamingHandler);

    /**
     * @brief Requests cooperative server shutdown.
     *
     * @details
     * Stops new connection admission and requests
     * cancellation of active server operations.
     *
     * Cancellation is propagated through the server's
     * cancellation facilities and active handler work.
     *
     * This function does not wait for all accepted
     * operations to finish.
     *
     * @note
     * The operation is noexcept.
     *
     * @warning
     * A cancellation request does not guarantee that
     * an already running application handler stops
     * immediately.
     *
     * @see stop()
     * @see stop_gracefully()
     */
    void request_stop() noexcept;

    /**
     * @brief Requests shutdown and waits for completion.
     *
     * @details
     * Requests cooperative cancellation of server
     * operations and waits for the internal server
     * to complete its shutdown process.
     *
     * The wait duration is bounded by wait_ms.
     *
     * This operation may be called from another thread
     * to stop a serving loop blocked in serve().
     *
     * @param wait_ms
     *   Maximum shutdown wait duration, in milliseconds.
     *
     *   Defaults to 5000 milliseconds.
     *
     * @return
     *   Success if shutdown completes, or a Vix error
     *   if shutdown fails or remains incomplete.
     *
     * @par Timeout behavior
     * A timeout reports shutdown_incomplete.
     *
     * The internal server retains ownership of
     * unfinished work so that shutdown can be
     * attempted again.
     *
     * @warning
     * A timeout does not mean that all resources
     * have been released.
     *
     * @see request_stop()
     * @see stop_gracefully()
     * @see stats()
     */
    [[nodiscard]]
    vix::Result<void> stop(
        std::uint32_t wait_ms = 5000);

    /**
     * @brief Attempts graceful shutdown before cancellation.
     *
     * @details
     * Stops accepting new connections and gives already
     * accepted operations an opportunity to complete.
     *
     * During the grace period, accepted work may finish
     * without receiving an immediate cancellation request.
     *
     * If work remains after the grace period, cooperative
     * cancellation is requested.
     *
     * The operation subsequently waits for shutdown
     * completion, subject to wait_ms.
     *
     * @param grace_ms
     *   Grace period in milliseconds during which
     *   accepted operations may finish.
     *
     *   The supported maximum is 30000 milliseconds.
     *
     * @param wait_ms
     *   Maximum duration, in milliseconds, for the
     *   final shutdown-completion wait.
     *
     *   Defaults to 5000 milliseconds.
     *
     * @return
     *   Success when shutdown completes, or a Vix
     *   error when configuration is invalid or
     *   shutdown cannot complete.
     *
     * @par Timeout behavior
     * If shutdown remains incomplete after the wait,
     * the server retains unfinished work and reports
     * an error.
     *
     * The caller may retry shutdown.
     *
     * @warning
     * The grace period does not guarantee that arbitrary
     * user handlers will finish before cancellation.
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
     * by the concurrent server core.
     *
     * The snapshot includes lifecycle information,
     * connection counters, request counters, resource
     * usage, and relevant error information.
     *
     * HTTPS-specific statistics also track connections
     * currently performing TLS handshakes.
     *
     * @return
     *   A ServerStats value representing the server's
     *   observed state at the time of the snapshot.
     *
     * @note
     * Statistics represent a snapshot and may change
     * immediately as concurrent operations progress.
     *
     * Reserved message bytes describe logical capacity,
     * not necessarily physically allocated memory.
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
     * Takes shared ownership of the internal concurrent
     * server core created during server initialization.
     */
    explicit HttpsConcurrentServer(
        std::shared_ptr<detail::ConcurrentCore<
            vix::http::PersistentServerSession,
            vix::network::TcpConnection>>);

    /**
     * @brief Shared ownership of the concurrent server core.
     *
     * @details
     * The core coordinates connection admission, TLS
     * negotiation, handler execution, cancellation,
     * statistics, and shutdown.
     */
    std::shared_ptr<detail::ConcurrentCore<
        vix::http::PersistentServerSession,
        vix::network::TcpConnection>>
        core_;
  };

} // namespace rix

#endif // RIX_HTTPS_SERVER_HPP
