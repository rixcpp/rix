#if !defined(RIX_STREAM_HPP)
#define RIX_STREAM_HPP

/**
 * @file Stream.hpp
 * @brief Bounded HTTP request and response streaming for Rix.
 *
 * @details
 * Defines the streaming exchange interface used to process
 * HTTP message bodies incrementally through Vix HTTP and
 * Networking facilities.
 *
 * Streaming allows an application to read incoming request
 * data and transmit outgoing response data without requiring
 * the complete message body to be held in memory.
 *
 * This header provides:
 * - StreamExchange: An interface for processing one streaming
 *   HTTP request-response exchange.
 * - StreamingHandler: A callback type for handling streamed
 *   HTTP requests.
 *
 * @par Execution model
 * Streaming operations use the Vix networking operation
 * and completion model.
 *
 * Each public read or write operation waits for the
 * corresponding Vix operation to complete before returning.
 *
 * Applications interact with these operations through
 * synchronous C++ function calls while Vix manages
 * the underlying network execution.
 *
 * @par Buffer ownership
 * Request-body buffers are supplied and owned by callers.
 *
 * A read operation may access the supplied buffer until
 * the operation returns.
 *
 * Response-body writes copy the supplied data into a
 * bounded Vix chunk before transmission.
 *
 * @par Resource management
 * Individual streaming operations are limited by a
 * configured maximum chunk size.
 *
 * Additional HTTP message and transfer limits are
 * enforced by the surrounding server infrastructure.
 *
 * @par Cancellation and deadlines
 * Each exchange carries a cancellation token and a
 * deadline used by its network operations.
 *
 * Applications can inspect the cancellation or deadline
 * state through StreamExchange::cancelled().
 *
 * @par Lifetime
 * A StreamExchange is valid only during the execution
 * of its associated StreamingHandler.
 *
 * Applications must not retain references or pointers
 * to the exchange for use after that invocation ends.
 *
 * @see StreamExchange
 * @see StreamingHandler
 */

#include <vix/Cancellation.hpp>
#include <vix/Deadline.hpp>
#include <vix/Result.hpp>
#include <vix/http/Http.hpp>
#include <vix/network/Provider.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace rix
{
  /**
   * @brief Represents an active streaming HTTP exchange.
   *
   * @details
   * StreamExchange provides operations for reading a request
   * body, beginning an HTTP response, transmitting response
   * body chunks, and completing the response.
   *
   * It operates on a Vix persistent HTTP server session
   * and uses a Vix network provider to execute operations.
   *
   * @par Request processing
   * The request body can be consumed incrementally through
   * read_body().
   *
   * Each successful read returns a StreamBodyChunk containing
   * the number of bytes read and an end-of-body indication.
   *
   * Once a read reports the end of the request body,
   * request_complete() returns true.
   *
   * @par Response processing
   * A streaming response normally follows this sequence:
   *
   * 1. begin_response() configures and starts the response.
   * 2. write_body() transmits response-body chunks.
   * 3. finish_response() completes response transmission.
   *
   * The underlying Vix HTTP session determines which
   * operations are valid in its current protocol state.
   *
   * @par Completion
   * A successful finish_response() marks the exchange
   * as finished.
   *
   * The internal buffered-response path can also mark
   * an exchange as finished after successful transmission.
   *
   * @par Ownership
   * The exchange borrows the Vix network provider.
   *
   * It retains shared ownership of the underlying
   * persistent HTTP server session.
   *
   * Cancellation and deadline information are retained
   * by value.
   *
   * @par Thread safety
   * StreamExchange does not provide a general guarantee
   * for simultaneous operations on the same instance.
   *
   * Applications should serialize operations according
   * to the HTTP exchange lifecycle.
   *
   * @par Example
   * @code{.cpp}
   * #include <array>
   * #include <cstddef>
   *
   * rix::StreamingHandler handler =
   *     [](const vix::http::StreamRequestHead &,
   *        rix::StreamExchange &exchange,
   *        vix::CancellationToken)
   *         -> vix::Result<void>
   * {
   *   std::array<std::byte, 4096> buffer{};
   *
   *   while (!exchange.request_complete())
   *   {
   *     auto chunk = exchange.read_body(buffer);
   *
   *     if (!chunk)
   *       return chunk.error();
   *
   *     // Process chunk.value().bytes bytes.
   *   }
   *
   *   vix::http::Response head;
   *   head.status_code = 200;
   *
   *   auto begun = exchange.begin_response(
   *       head, std::uint64_t{0});
   *
   *   if (!begun)
   *     return begun.error();
   *
   *   return exchange.finish_response();
   * };
   * @endcode
   *
   * @warning
   * The exchange must not outlive its StreamingHandler.
   *
   * @warning
   * Do not issue overlapping read or write operations
   * unless such use is explicitly supported by the
   * underlying session contract.
   *
   * @see StreamingHandler
   * @see read_body()
   * @see begin_response()
   * @see write_body()
   * @see finish_response()
   */
  class StreamExchange final
  {
  public:
    /**
     * @brief Constructs a streaming HTTP exchange.
     *
     * @details
     * Associates the exchange with a Vix network provider
     * and persistent HTTP server session.
     *
     * It also stores the cancellation token, operation
     * deadline, maximum chunk size, and response connection
     * closure policy.
     *
     * @param provider
     *   Network provider used to execute Vix operations.
     *
     * @param session
     *   Shared ownership of the persistent HTTP session
     *   associated with this exchange.
     *
     * @param cancellation
     *   Cancellation token governing exchange operations.
     *
     * @param deadline
     *   Deadline associated with exchange operations.
     *
     * @param max_chunk_bytes
     *   Maximum permitted size of an individual streaming
     *   read or write chunk, expressed in bytes.
     *
     * @param close_after_response
     *   Whether the HTTP session should be closed after
     *   the response rather than retained for reuse.
     *
     * @par Ownership
     * The provider is borrowed and must remain valid.
     *
     * The session is held through std::shared_ptr.
     *
     * @note
     * The constructor stores configuration without
     * performing explicit validation of the chunk size.
     *
     * @warning
     * The network provider and associated exchange
     * infrastructure must remain valid throughout use.
     */
    StreamExchange(
        vix::network::Provider &provider,
        std::shared_ptr<
            vix::http::PersistentServerSession>
            session,
        vix::CancellationToken cancellation,
        vix::Deadline deadline,
        std::size_t max_chunk_bytes,
        bool close_after_response);

    /**
     * @brief Disables copy construction.
     *
     * @details
     * A streaming exchange maintains protocol state
     * and references an active network session.
     *
     * Copy construction is not supported.
     */
    StreamExchange(const StreamExchange &) = delete;

    /**
     * @brief Disables copy assignment.
     *
     * @details
     * An exchange cannot replace its associated
     * session and protocol state through copying.
     */
    StreamExchange &operator=(
        const StreamExchange &) = delete;

    /**
     * @brief Reads the next chunk of the HTTP request body.
     *
     * @details
     * Reads request-body data from the associated
     * persistent HTTP session into a caller-owned
     * writable byte buffer.
     *
     * The operation waits for the corresponding Vix
     * network completion before returning.
     *
     * A successful result contains a StreamBodyChunk
     * describing the bytes read and whether the end
     * of the request body was reached.
     *
     * When the returned chunk reports end-of-body,
     * the exchange records request completion.
     *
     * @param buffer
     *   Writable byte span receiving the next portion
     *   of the request body.
     *
     * @return
     *   A vix::Result containing StreamBodyChunk
     *   on success, or a Vix error on failure.
     *
     * @par Buffer constraints
     * The buffer must be non-empty.
     *
     * Its size must not exceed chunk_limit().
     *
     * An empty or oversized buffer is rejected
     * with the Rix invalid_configuration error.
     *
     * @par Ownership and lifetime
     * The supplied buffer remains owned by the caller.
     *
     * The underlying read operation may access its
     * storage until read_body() returns.
     *
     * After the operation completes, the caller
     * may inspect or reuse the buffer.
     *
     * @par Request completion
     * The end-of-body indication is available through
     * the returned StreamBodyChunk::end member.
     *
     * Once observed, request_complete() returns true.
     *
     * @par Example
     * @code{.cpp}
     * std::array<std::byte, 4096> buffer{};
     *
     * auto result = exchange.read_body(buffer);
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     *
     * auto chunk = result.take();
     *
     * // Only the first chunk.bytes bytes are valid data.
     *
     * if (chunk.end)
     * {
     *   // End of the request body was reached.
     * }
     * @endcode
     *
     * @par Error handling
     * Network failures, cancellation, deadline expiration,
     * invalid session state, or invalid buffer configuration
     * may prevent successful completion.
     *
     * @note
     * Reading consumes request-body data.
     * Previously consumed data is not automatically
     * available for subsequent reads.
     *
     * @see request_complete()
     * @see chunk_limit()
     * @see cancelled()
     */
    [[nodiscard]]
    vix::Result<vix::http::StreamBodyChunk>
    read_body(std::span<std::byte> buffer);

    /**
     * @brief Begins transmission of a streaming HTTP response.
     *
     * @details
     * Initiates the response using the supplied
     * Vix HTTP response metadata.
     *
     * The response head contains the status and
     * header information used for the outgoing response.
     *
     * The optional body length communicates whether
     * the total body size is known to the caller.
     *
     * HTTP framing and the validity of the supplied
     * metadata are handled by the underlying Vix session.
     *
     * The function waits for the corresponding network
     * operation to complete before returning.
     *
     * @param head
     *   Vix HTTP response containing the response
     *   status and headers.
     *
     * @param body_length
     *   Total response-body length in bytes when known,
     *   or std::nullopt when the length is unspecified.
     *
     * @return
     *   Success when the response-begin operation
     *   completes, or a Vix error on failure.
     *
     * @par Example
     * @code{.cpp}
     * vix::http::Response head;
     * head.status_code = 200;
     *
     * auto result = exchange.begin_response(
     *     head, std::uint64_t{1024});
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     * @endcode
     *
     * @par Protocol state
     * Beginning a response does not indicate that
     * the response body has been transmitted.
     *
     * The exchange must subsequently follow the
     * response-writing and completion requirements
     * of the underlying HTTP session.
     *
     * @warning
     * Applications must ensure that the declared
     * body length is consistent with the body
     * data they intend to transmit.
     *
     * @see write_body()
     * @see finish_response()
     */
    [[nodiscard]]
    vix::Result<void> begin_response(
        const vix::http::Response &head,
        std::optional<std::uint64_t> body_length);

    /**
     * @brief Writes a chunk of the HTTP response body.
     *
     * @details
     * Transmits response-body data through the associated
     * persistent HTTP session.
     *
     * The input span is read-only and remains owned
     * by the caller.
     *
     * Vix copies the supplied data into a bounded
     * internal chunk before network transmission.
     *
     * This function waits for the network operation
     * to complete before returning.
     *
     * @param body
     *   Read-only byte span containing response-body
     *   data to transmit.
     *
     * @return
     *   Success when the write operation completes,
     *   or a Vix error on failure.
     *
     * @par Chunk constraints
     * The supplied body must not be empty.
     *
     * Its size must not exceed chunk_limit().
     *
     * An empty or oversized chunk is rejected
     * with the Rix invalid_configuration error.
     *
     * @par Buffer ownership
     * The supplied memory remains caller-owned.
     *
     * The caller may reuse or release its input
     * buffer after write_body() returns.
     *
     * @par Example
     * @code{.cpp}
     * std::array<std::byte, 4> data{};
     *
     * auto result = exchange.write_body(data);
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     * @endcode
     *
     * @note
     * Successful network completion does not establish
     * that the remote application has processed
     * the transmitted bytes.
     *
     * @warning
     * Callers must respect the response-body size
     * declared through begin_response() and any
     * configured server resource limits.
     *
     * @see begin_response()
     * @see finish_response()
     * @see chunk_limit()
     */
    [[nodiscard]]
    vix::Result<void> write_body(
        std::span<const std::byte> body);

    /**
     * @brief Completes the streaming HTTP response.
     *
     * @details
     * Requests completion of the response through
     * the underlying persistent HTTP session.
     *
     * The operation waits for its Vix network
     * completion before returning.
     *
     * When completion succeeds, the exchange
     * records its finished state.
     *
     * @return
     *   Success when the response-completion operation
     *   succeeds, or a Vix error on failure.
     *
     * @par Completion state
     * A successful call sets finished() to true.
     *
     * If completion fails, this function does not
     * mark the response as successfully finished.
     *
     * @par Example
     * @code{.cpp}
     * auto result = exchange.finish_response();
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     *
     * // The streaming response has completed.
     * @endcode
     *
     * @note
     * The connection's subsequent availability for
     * reuse depends on session state and the
     * configured connection closure policy.
     *
     * @see begin_response()
     * @see write_body()
     * @see finished()
     */
    [[nodiscard]]
    vix::Result<void> finish_response();

    /**
     * @brief Reports whether the response is finished.
     *
     * @details
     * Returns the completion state maintained
     * by the exchange.
     *
     * The state becomes true after a successful
     * finish_response() or successful transmission
     * through the internal buffered-response path.
     *
     * @return
     *   true if response completion was recorded;
     *   otherwise false.
     *
     * @note
     * A finished response does not imply that the
     * client application has processed its contents.
     *
     * @see finish_response()
     */
    [[nodiscard]]
    bool finished() const noexcept
    {
      return finished_;
    }

    /**
     * @brief Reports whether the request body is complete.
     *
     * @details
     * Indicates whether a successful read_body()
     * operation has observed the end-of-body marker.
     *
     * @return
     *   true once the end of the request body
     *   has been observed; otherwise false.
     *
     * @note
     * This property concerns request-body reception,
     * not response transmission.
     *
     * @see read_body()
     * @see finished()
     */
    [[nodiscard]]
    bool request_complete() const noexcept
    {
      return request_complete_;
    }

    /**
     * @brief Returns the maximum streaming chunk size.
     *
     * @details
     * Retrieves the per-operation chunk size
     * configured when the exchange was created.
     *
     * This limit applies to read_body() and
     * write_body() operations.
     *
     * @return
     *   Maximum permitted chunk size, in bytes.
     *
     * @note
     * The chunk limit is different from the
     * maximum total request or response size.
     *
     * @see read_body()
     * @see write_body()
     */
    [[nodiscard]]
    std::size_t chunk_limit() const noexcept
    {
      return max_chunk_bytes_;
    }

    /**
     * @brief Reports cancellation or deadline expiration.
     *
     * @details
     * Evaluates the exchange's cancellation token
     * and deadline.
     *
     * The result is true when either:
     * - Cancellation has been requested.
     * - The exchange deadline has been reached.
     *
     * @return
     *   true when cancellation has been requested
     *   or the deadline has expired; otherwise false.
     *
     * @par Example
     * @code{.cpp}
     * if (exchange.cancelled())
     * {
     *   // Stop producing additional response data.
     * }
     * @endcode
     *
     * @note
     * This operation does not determine whether
     * the remote client has disconnected.
     *
     * @note
     * Cancellation is cooperative. A true result
     * does not mean all ongoing work has already stopped.
     *
     * @see read_body()
     * @see write_body()
     */
    [[nodiscard]]
    bool cancelled() const noexcept
    {
      return cancellation_.is_cancel_requested() ||
             deadline_.reached();
    }

  private:
    friend class App;

    /**
     * @brief Attempts to transmit a complete buffered response.
     *
     * @details
     * Internal optimization used by App when a complete
     * HTTP response body is already available.
     *
     * The operation first asks Vix to prepare a
     * buffered response transmission.
     *
     * If Vix reports that the response exceeds its
     * aggregate buffered-message ceiling, the function
     * returns false so the caller can use the existing
     * bounded streaming path.
     *
     * No response bytes have been transmitted when
     * false is returned for this condition.
     *
     * If preparation succeeds, the response is
     * transmitted and the operation waits for completion.
     *
     * @param response
     *   Complete buffered HTTP response to transmit.
     *
     * @return
     *   A vix::Result containing:
     *   - true when buffered transmission succeeds.
     *   - false when buffered preparation exceeds
     *     Vix's message-size ceiling.
     *   - An error for other failures.
     *
     * @par Completion
     * Successful buffered transmission marks the
     * exchange as finished.
     *
     * @note
     * This method is an internal application optimization,
     * not part of the public streaming handler interface.
     *
     * @see App
     * @see finished()
     */
    [[nodiscard]]
    vix::Result<bool> try_send_buffered_response(
        const vix::http::Response &response);

    /**
     * @brief Borrowed network provider.
     *
     * @details
     * Used to execute underlying Vix network operations.
     *
     * The provider is not owned by StreamExchange
     * and must remain valid throughout its use.
     */
    vix::network::Provider *provider_;

    /**
     * @brief Shared ownership of the HTTP session.
     *
     * @details
     * Retains the persistent server session associated
     * with this streaming exchange.
     */
    std::shared_ptr<
        vix::http::PersistentServerSession>
        session_;

    /**
     * @brief Cancellation token for exchange operations.
     */
    vix::CancellationToken cancellation_;

    /**
     * @brief Deadline for exchange operations.
     */
    vix::Deadline deadline_;

    /**
     * @brief Maximum permitted streaming chunk size.
     *
     * Expressed in bytes.
     */
    std::size_t max_chunk_bytes_;

    /**
     * @brief Connection closure policy after the response.
     *
     * @details
     * Indicates whether response completion should
     * terminate the associated HTTP connection
     * instead of permitting connection reuse.
     */
    bool close_after_response_;

    /**
     * @brief Recorded response completion state.
     *
     * Defaults to false.
     */
    bool finished_{};

    /**
     * @brief Recorded request-body completion state.
     *
     * Defaults to false.
     */
    bool request_complete_{};
  };

  /**
   * @brief Callback type for processing a streaming HTTP request.
   *
   * @details
   * StreamingHandler represents an application callback
   * that processes an HTTP exchange through StreamExchange.
   *
   * The callback receives:
   * - The HTTP request head.
   * - The active streaming exchange.
   * - A Vix cancellation token.
   *
   * The handler can consume the incoming request body
   * incrementally and produce a response through the
   * exchange's streaming operations.
   *
   * @par Parameters
   * - head: Borrowed HTTP request metadata.
   * - exchange: Active streaming exchange.
   * - cancellation: Cancellation token for the operation.
   *
   * @par Return value
   * A vix::Result<void> indicating successful completion
   * or an error.
   *
   * @par Response completion
   * The concurrent streaming server implementation
   * requires the exchange to be finished when a
   * successful handler invocation returns.
   *
   * Returning success without completing the response
   * is treated as an invalid session state.
   *
   * @par Lifetime
   * The request head and exchange must not be retained
   * beyond their supported invocation lifetime.
   *
   * @par Cancellation
   * Application code should respond cooperatively
   * to cancellation and deadline expiration.
   *
   * @warning
   * StreamingHandler implementations must respect
   * the configured resource limits and must not
   * issue overlapping operations without an explicit
   * underlying session guarantee.
   *
   * @see StreamExchange
   */
  using StreamingHandler =
      std::function<vix::Result<void>(
          const vix::http::StreamRequestHead &,
          StreamExchange &,
          vix::CancellationToken)>;

} // namespace rix

#endif // RIX_STREAM_HPP
