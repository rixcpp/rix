#if !defined(RIX_SSE_HPP)
#define RIX_SSE_HPP

/**
 * @file Sse.hpp
 * @brief Server-Sent Events (SSE) streaming interfaces for Rix.
 *
 * @details
 * Defines the public types and operations used to produce
 * Server-Sent Events over HTTP connections.
 *
 * Server-Sent Events provide a unidirectional communication
 * mechanism in which an HTTP server transmits a sequence
 * of events to a connected client.
 *
 * Web browsers can consume SSE streams through the
 * EventSource API.
 *
 * This header provides:
 * - SSE-specific error identities.
 * - SseEvent: An event and its optional metadata.
 * - SseOptions: Resource limits for event transmission.
 * - SseWriter: An interface for writing events and comments.
 * - SseProducer: A callback for producing events.
 * - SseBody: A producer and its configuration.
 *
 * @par Streaming model
 * SSE output is transmitted through an associated Rix
 * StreamExchange rather than accumulated as a complete
 * response body.
 *
 * The writer exposes event and comment operations
 * while enforcing the resource policy of the streaming
 * implementation.
 *
 * @par Resource management
 * SSE configuration provides limits for individual events,
 * total transmitted data, and the number of events.
 *
 * The server's underlying streaming response limit
 * is also represented in the writer's configuration.
 *
 * @par Cancellation
 * SSE producers can inspect cancellation state through
 * SseWriter::cancelled().
 *
 * Producers should terminate appropriately when the
 * associated streaming operation is cancelled.
 *
 * @par Security
 * Event content and metadata may originate from untrusted
 * application data.
 *
 * Applications must not assume that arbitrary strings
 * can be used safely as SSE protocol fields.
 *
 * @note
 * SSE is a server-to-client streaming protocol.
 * It does not provide bidirectional messaging like
 * WebSocket.
 *
 * @see SseEvent
 * @see SseOptions
 * @see SseWriter
 * @see SseProducer
 */

#include <vix/Error.hpp>
#include <vix/Result.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace rix
{
  class App;
  class StreamExchange;

  /**
   * @brief Error identity for invalid SSE event data.
   *
   * @details
   * Identifies an error associated with an SSE event
   * that cannot be accepted or represented according
   * to the writer's validation requirements.
   *
   * Error domain: "rix.sse".
   * Identity value: 1.
   *
   * @see SseEvent
   * @see SseWriter::send()
   */
  inline constexpr auto invalid_sse_event =
      vix::ErrorIdentity::define<"rix.sse">(1);

  /**
   * @brief Error identity for exceeded SSE resource limits.
   *
   * @details
   * Identifies an SSE operation that exceeds one of
   * the limits enforced during event transmission.
   *
   * The SSE configuration includes limits on event
   * size, total transmitted bytes, and event count.
   *
   * Error domain: "rix.sse".
   * Identity value: 2.
   *
   * @see SseOptions
   * @see SseWriter
   */
  inline constexpr auto sse_limit_exceeded =
      vix::ErrorIdentity::define<"rix.sse">(2);

  /**
   * @brief Represents an event in a Server-Sent Events stream.
   *
   * @details
   * SseEvent contains the data and metadata associated
   * with an SSE event.
   *
   * An SSE event can contain:
   * - Data delivered to the client.
   * - An optional application-defined event type.
   * - An optional event identifier.
   * - An optional reconnection delay.
   *
   * The event is supplied to SseWriter::send(), which
   * is responsible for transmitting its representation
   * through the associated streaming exchange.
   *
   * @par Event data
   * The data member contains the application payload.
   *
   * SSE is text-oriented. Applications commonly use
   * plain text or serialized JSON as event data.
   *
   * @par Event identifiers
   * Event identifiers may be used by compatible clients
   * to track the most recently received event.
   *
   * Applications requiring event replay must implement
   * the corresponding server-side retention and
   * recovery mechanisms.
   *
   * @par Reconnection
   * The retry_ms member represents an optional
   * reconnection delay expressed in milliseconds.
   *
   * It is an instruction to compatible clients,
   * not a guarantee that reconnection will occur.
   *
   * @par Example
   * @code{.cpp}
   * rix::SseEvent event;
   *
   * event.event = "notification";
   * event.data = "A new notification is available";
   * event.id = "42";
   * event.retry_ms = 3000;
   * @endcode
   *
   * @warning
   * Event data and metadata must respect the SSE
   * protocol's framing requirements.
   *
   * @see SseWriter::send()
   */
  struct SseEvent
  {
    /**
     * @brief Application payload carried by the event.
     *
     * @details
     * Contains the textual event data to be delivered
     * to the connected client.
     *
     * Applications may store serialized JSON or other
     * text representations in this field.
     *
     * Defaults to an empty string.
     *
     * @note
     * The exact wire representation, including multiline
     * formatting, is determined by the SSE serializer.
     */
    std::string data;

    /**
     * @brief Optional application-defined event type.
     *
     * @details
     * Identifies the category of the event.
     *
     * Compatible SSE clients can use event types
     * to distinguish different application messages.
     *
     * For example, an application may define event
     * types such as "notification" or "progress".
     *
     * Defaults to an empty string.
     *
     * @note
     * Event type names are application-defined.
     * Their interpretation belongs to the client.
     */
    std::string event;

    /**
     * @brief Optional event identifier.
     *
     * @details
     * Associates an identifier with the event.
     *
     * SSE clients may track event identifiers and
     * use them when reconnecting to a stream.
     *
     * Defaults to an empty string.
     *
     * @warning
     * An event identifier does not automatically
     * provide durable event storage or replay.
     */
    std::string id;

    /**
     * @brief Optional client reconnection delay.
     *
     * @details
     * Represents a requested reconnection delay
     * expressed in milliseconds.
     *
     * A compatible client may use this value when
     * attempting to reconnect after a connection loss.
     *
     * Defaults to std::nullopt.
     *
     * @note
     * The actual reconnection behavior remains under
     * client control.
     */
    std::optional<std::uint32_t> retry_ms;
  };

  /**
   * @brief Configures resource limits for SSE transmission.
   *
   * @details
   * SseOptions defines the limits used by an SSE writer
   * to constrain event production and transmitted data.
   *
   * These settings help prevent an event producer from
   * generating unbounded output through a single stream.
   *
   * @par Default configuration
   * - Maximum event size: 16 KiB.
   * - Maximum total output: 1 MiB.
   * - Maximum event count: 256.
   *
   * @par Resource boundaries
   * The SSE writer also receives a server-level limit
   * associated with its underlying streaming exchange.
   *
   * The application must respect both SSE-specific
   * limits and the surrounding HTTP server limits.
   *
   * @par Example
   * @code{.cpp}
   * rix::SseOptions options;
   *
   * options.max_event_bytes = 8192;
   * options.max_total_bytes = 512 * 1024;
   * options.max_events = 100;
   * @endcode
   *
   * @note
   * These limits govern SSE output.
   *
   * They do not independently bound memory allocated
   * by application-defined producer logic.
   *
   * @see SseWriter
   */
  struct SseOptions
  {
    /**
     * @brief Maximum permitted size of an SSE event.
     *
     * @details
     * Configures the event-size limit in bytes.
     *
     * Defaults to 16384 bytes (16 KiB).
     *
     * The precise accounting of serialized framing
     * and event content is implementation-defined
     * by the Rix SSE writer.
     *
     * @see SseWriter::send()
     */
    std::size_t max_event_bytes{16 * 1024};

    /**
     * @brief Maximum permitted aggregate SSE output.
     *
     * @details
     * Configures the total byte budget available
     * to an SSE stream.
     *
     * Defaults to 1048576 bytes (1 MiB).
     *
     * This limit is distinct from the maximum size
     * of an individual event.
     *
     * @see SseWriter::bytes_sent()
     */
    std::uint64_t max_total_bytes{1024 * 1024};

    /**
     * @brief Maximum permitted number of SSE events.
     *
     * @details
     * Configures the event-count limit for a writer.
     *
     * Defaults to 256.
     *
     * @note
     * The treatment of SSE comments is separate from
     * the conceptual count of application events.
     * Exact counting rules depend on the implementation.
     *
     * @see SseWriter::events_sent()
     */
    std::size_t max_events{256};
  };

  /**
   * @brief Writes events to an active SSE streaming exchange.
   *
   * @details
   * SseWriter provides the operations exposed to
   * application-defined SSE producers.
   *
   * It allows producers to send events, write protocol
   * comments, inspect cancellation state, and observe
   * transmission counters.
   *
   * @par Ownership and lifetime
   * SseWriter holds a non-owning pointer to an
   * existing StreamExchange.
   *
   * The streaming exchange must remain alive while
   * the writer is used.
   *
   * Writers are constructed internally by App.
   * Applications receive access through SseProducer.
   *
   * @par Resource limits
   * The writer retains the configured SseOptions
   * and a server-level output limit.
   *
   * Output must remain within the limits enforced
   * by the streaming implementation.
   *
   * @par Cancellation
   * Producers can call cancelled() to inspect whether
   * cancellation has been observed or requested by
   * the associated streaming operation.
   *
   * @par Thread safety
   * SseWriter does not expose a general guarantee
   * permitting simultaneous writes from multiple
   * application threads.
   *
   * Producers should use the writer within its
   * documented invocation lifetime and execution context.
   *
   * @par Example
   * @code{.cpp}
   * rix::SseProducer producer =
   *     [](rix::SseWriter &writer)
   *         -> vix::Result<void>
   * {
   *   rix::SseEvent event;
   *   event.event = "message";
   *   event.data = "Hello from Rix";
   *
   *   return writer.send(event);
   * };
   * @endcode
   *
   * @warning
   * Do not retain a reference or pointer to SseWriter
   * beyond the producer invocation.
   *
   * @see SseProducer
   * @see SseEvent
   * @see SseOptions
   * @see StreamExchange
   */
  class SseWriter final
  {
  public:
    /**
     * @brief Disables copying of SSE writers.
     *
     * @details
     * A writer refers to a particular streaming
     * exchange and maintains transmission counters.
     *
     * Copy construction is disabled.
     */
    SseWriter(const SseWriter &) = delete;

    /**
     * @brief Disables SSE writer copy assignment.
     *
     * @details
     * A writer's exchange association and accounting
     * state cannot be replaced through copy assignment.
     */
    SseWriter &operator=(const SseWriter &) = delete;

    /**
     * @brief Sends an SSE event through the active stream.
     *
     * @details
     * Submits the supplied SseEvent for serialization
     * and transmission through the associated
     * streaming exchange.
     *
     * The event may contain application data,
     * an event type, an identifier, and an optional
     * reconnection delay.
     *
     * The operation is subject to the configured
     * event and aggregate output limits.
     *
     * @param event
     *   Event to transmit.
     *
     * @return
     *   A successful vix::Result<void> when the
     *   operation completes successfully, or a
     *   Vix error when transmission fails.
     *
     * @par Error categories
     * SSE-specific errors may include:
     * - invalid_sse_event for unacceptable event data.
     * - sse_limit_exceeded for exceeded resource limits.
     *
     * Network failures, cancellation, and deadlines
     * may also prevent successful transmission.
     *
     * @par Example
     * @code{.cpp}
     * rix::SseEvent event;
     * event.event = "progress";
     * event.data = "50";
     *
     * auto result = writer.send(event);
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     * @endcode
     *
     * @warning
     * The producer must handle unsuccessful results
     * rather than assuming the client received the event.
     *
     * @see SseEvent
     * @see SseOptions
     * @see events_sent()
     */
    [[nodiscard]]
    vix::Result<void> send(const SseEvent &event);

    /**
     * @brief Writes a comment to the SSE stream.
     *
     * @details
     * Requests transmission of an SSE protocol comment.
     *
     * SSE comments are distinct from application
     * events and are not ordinarily dispatched as
     * message events by compatible EventSource clients.
     *
     * Comments can be useful for application diagnostics
     * or heartbeat-style stream traffic.
     *
     * @param text
     *   Comment text to transmit.
     *
     * @return
     *   Success when the write completes, or a Vix
     *   error when it fails.
     *
     * @par Example
     * @code{.cpp}
     * auto result = writer.comment("heartbeat");
     *
     * if (!result)
     * {
     *   return result.error();
     * }
     * @endcode
     *
     * @note
     * Calling this function does not establish
     * automatic heartbeat scheduling.
     *
     * @warning
     * Comment text must be compatible with the
     * SSE framing rules enforced by the writer.
     *
     * @see send()
     */
    [[nodiscard]]
    vix::Result<void> comment(std::string_view text);

    /**
     * @brief Reports the SSE writer's cancellation state.
     *
     * @details
     * Allows a producer to inspect whether the
     * associated streaming operation has been
     * cancelled or marked for cancellation.
     *
     * Producers can use this observation to avoid
     * generating additional application events
     * after cancellation.
     *
     * @return
     *   true when cancellation is reported by the
     *   associated operation; otherwise false.
     *
     * @note
     * This operation is noexcept.
     *
     * @note
     * The cancellation state may change immediately
     * after being inspected.
     *
     * @see SseProducer
     */
    [[nodiscard]]
    bool cancelled() const noexcept;

    /**
     * @brief Returns the writer's event counter.
     *
     * @details
     * Retrieves the number of events recorded
     * by this writer.
     *
     * The counter is initialized to zero.
     *
     * @return
     *   Current event count.
     *
     * @note
     * Exact accounting rules for successful writes,
     * rejected events, and comments are determined
     * by the implementation.
     *
     * @see SseOptions::max_events
     */
    [[nodiscard]]
    std::size_t events_sent() const noexcept
    {
      return events_;
    }

    /**
     * @brief Returns the writer's transmitted-byte counter.
     *
     * @details
     * Retrieves the byte count maintained by
     * the SSE writer.
     *
     * The counter is initialized to zero.
     *
     * @return
     *   Current byte count.
     *
     * @note
     * The precise treatment of SSE framing bytes,
     * comments, and unsuccessful writes depends
     * on the writer implementation.
     *
     * @see SseOptions::max_total_bytes
     */
    [[nodiscard]]
    std::uint64_t bytes_sent() const noexcept
    {
      return bytes_;
    }

  private:
    friend class App;

    /**
     * @brief Constructs an SSE writer for an active exchange.
     *
     * @details
     * Associates the writer with an existing
     * StreamExchange and initializes its
     * resource limits.
     *
     * Construction is restricted to App.
     *
     * @param exchange
     *   Streaming exchange borrowed by the writer.
     *
     * @param options
     *   SSE-specific resource configuration.
     *
     * @param server_limit
     *   Server-level output byte limit.
     *
     * @pre
     * The streaming exchange must remain alive
     * throughout the writer's use.
     */
    SseWriter(
        StreamExchange &exchange,
        SseOptions options,
        std::uint64_t server_limit)
        : exchange_(&exchange),
          options_(options),
          server_limit_(server_limit)
    {
    }

    /**
     * @brief Writes serialized data to the SSE stream.
     *
     * @details
     * Internal output operation used by the writer's
     * public transmission functions.
     *
     * @param bytes
     *   Data to write.
     *
     * @param event
     *   Indicates whether the write is associated
     *   with an SSE event for internal accounting.
     *
     * @return
     *   Success when the write completes, or a
     *   Vix error on failure.
     *
     * @see send()
     * @see comment()
     */
    [[nodiscard]]
    vix::Result<void> write(
        std::string_view bytes,
        bool event);

    /**
     * @brief Non-owning pointer to the active exchange.
     *
     * @details
     * The associated StreamExchange is owned by
     * the surrounding server infrastructure.
     *
     * The writer must not outlive that exchange.
     */
    StreamExchange *exchange_;

    /**
     * @brief SSE-specific transmission limits.
     */
    SseOptions options_;

    /**
     * @brief Server-level output byte limit.
     *
     * @details
     * Represents the additional streaming response
     * budget supplied when the writer is created.
     */
    std::uint64_t server_limit_;

    /**
     * @brief Number of events recorded by the writer.
     *
     * Initialized to zero.
     */
    std::size_t events_{};

    /**
     * @brief Number of output bytes recorded by the writer.
     *
     * Initialized to zero.
     */
    std::uint64_t bytes_{};
  };

  /**
   * @brief Callback type for producing SSE stream content.
   *
   * @details
   * SseProducer defines an application callback that
   * receives an SseWriter and produces SSE output.
   *
   * The producer may use send() and comment() to
   * transmit events and comments.
   *
   * It can also inspect cancellation state
   * through SseWriter::cancelled().
   *
   * @par Parameters
   * - writer: Borrowed reference to the active SSE writer.
   *
   * @par Return value
   * A vix::Result<void> indicating successful completion
   * or an error.
   *
   * @par Lifetime
   * The supplied writer is valid only for the
   * producer's supported execution lifetime.
   *
   * The producer must not retain the writer reference
   * for use after invocation has completed.
   *
   * @par Example
   * @code{.cpp}
   * rix::SseProducer producer =
   *     [](rix::SseWriter &writer)
   *         -> vix::Result<void>
   * {
   *   if (writer.cancelled())
   *   {
   *     return vix::Result<void>::success();
   *   }
   *
   *   rix::SseEvent event;
   *   event.event = "status";
   *   event.data = "ready";
   *
   *   return writer.send(event);
   * };
   * @endcode
   *
   * @warning
   * Producers must respect configured resource limits
   * and handle write failures appropriately.
   *
   * @see SseWriter
   * @see SseBody
   */
  using SseProducer =
      std::function<vix::Result<void>(SseWriter &)>;

  /**
   * @brief Associates an SSE producer with its configuration.
   *
   * @details
   * SseBody groups an application-defined SseProducer
   * with the SseOptions used during event transmission.
   *
   * It represents the producer and resource policy
   * associated with an SSE response.
   *
   * @par Ownership
   * SseBody owns its producer callable and stores
   * the associated options by value.
   *
   * @par Lifetime
   * The response-processing infrastructure is responsible
   * for maintaining the producer for the duration
   * required by its SSE delivery operation.
   *
   * @see SseProducer
   * @see SseOptions
   * @see SseWriter
   */
  struct SseBody
  {
    /**
     * @brief Callable used to produce SSE output.
     *
     * @details
     * The producer receives an SseWriter when
     * invoked by the SSE delivery infrastructure.
     */
    SseProducer producer;

    /**
     * @brief Resource limits associated with the producer.
     *
     * @details
     * Controls the configured event size, total output
     * size, and number of events.
     */
    SseOptions options;
  };

} // namespace rix

#endif // RIX_SSE_HPP
