#if !defined(RIX_RESPONSE_HPP)
#define RIX_RESPONSE_HPP

/**
 * @file Response.hpp
 * @brief HTTP response construction and delivery configuration for Rix.
 *
 * @details
 * Defines the Response interface used by Rix applications to
 * construct HTTP responses returned by request handlers and
 * middleware components.
 *
 * The interface supports:
 * - HTTP status codes and response headers.
 * - Plain-text and JSON response bodies.
 * - File-based response bodies.
 * - Server-Sent Events (SSE).
 * - HTTP response cookies.
 * - Completion callbacks following successful delivery.
 *
 * Response wraps a vix::http::Response and provides additional
 * metadata for response-delivery operations.
 *
 * @par Response construction
 * Most configuration methods return a reference to the same
 * Response instance, allowing fluent method chaining.
 *
 * @par Ownership
 * Response owns its underlying HTTP response, optional file
 * metadata, optional SSE body, and completion callback.
 *
 * The underlying HTTP response can be extracted with take().
 * Auxiliary delivery information is exposed through separate
 * accessors.
 *
 * @par Error handling
 * Response configuration methods may throw C++ exceptions
 * when their inputs are invalid or when an underlying
 * operation fails.
 *
 * Actual network transmission is handled by the surrounding
 * Rix and Vix server infrastructure.
 *
 * @par Security
 * Response headers, cookies, file paths, and serialized
 * content must be constructed from validated application data.
 *
 * Rix response construction does not replace authorization,
 * content validation, or output encoding.
 *
 * @see Response
 * @see Json
 * @see CookieOptions
 * @see SseOptions
 */

#include <rix/Json.hpp>
#include <rix/Cookies.hpp>
#include <rix/Sse.hpp>

#include <vix/http/Http.hpp>

#include <string>
#include <string_view>
#include <optional>
#include <functional>
#include <utility>

namespace rix
{
  /**
   * @brief Represents an HTTP response produced by a Rix application.
   *
   * @details
   * Response provides a convenient interface for configuring
   * HTTP status codes, headers, and response bodies.
   *
   * It also supports response-delivery features that require
   * additional information beyond a buffered HTTP response,
   * including file transfers, SSE producers, and completion
   * callbacks.
   *
   * @par Fluent interface
   * Configuration functions return Response&, allowing
   * multiple operations to be chained.
   *
   * @par Example: Text response
   * @code{.cpp}
   * rix::Response response;
   *
   * response.status(200)
   *         .text("Hello from Rix");
   * @endcode
   *
   * @par Example: JSON response
   * @code{.cpp}
   * rix::Response response;
   *
   * response.created().json(
   *     "id", 42,
   *     "name", "Alice"
   * );
   * @endcode
   *
   * @par Body configuration
   * Text and JSON bodies are represented by the underlying
   * Vix HTTP response.
   *
   * File and SSE delivery use additional response metadata
   * interpreted by the server's response-processing layer.
   *
   * @par Lifetime
   * The Response instance owns its configured state.
   * References and pointers returned by its accessors
   * remain subject to the lifetime and mutation of that state.
   *
   * @note
   * Constructing a Response does not send data to a client.
   * Delivery occurs when the server processes the response.
   *
   * @warning
   * A successful response construction operation does not
   * guarantee successful network transmission.
   *
   * @see FileBody
   * @see on_complete()
   * @see take()
   */
  class Response
  {
  public:
    /**
     * @brief Describes a file selected as an HTTP response body.
     *
     * @details
     * FileBody contains the filesystem path and declared
     * media type of a file intended for transmission.
     *
     * This structure stores delivery metadata rather than
     * the complete contents of the file.
     *
     * File access and transmission are performed by the
     * server's response-processing infrastructure.
     *
     * @par Ownership
     * FileBody owns its path and content-type strings.
     *
     * It does not itself own an open filesystem handle
     * or establish a file-deletion policy.
     *
     * @warning
     * The path must refer to a file that the application
     * is authorized to expose.
     *
     * Never construct sensitive filesystem paths directly
     * from untrusted client input.
     *
     * @see file()
     * @see file_body()
     */
    struct FileBody
    {
      /**
       * @brief Filesystem path of the response file.
       *
       * @details
       * Identifies the file intended to be read and sent
       * as the HTTP response body.
       *
       * The path is owned as a std::string.
       *
       * @note
       * Storing the path does not guarantee that the file
       * currently exists or can be read.
       */
      std::string path;

      /**
       * @brief Declared media type of the response file.
       *
       * @details
       * Contains the Content-Type value associated with
       * the file response.
       *
       * For example, "application/pdf" or "image/png".
       *
       * @warning
       * This is application-provided metadata, not a
       * verification of the file's actual contents.
       */
      std::string content_type;
    };

    /**
     * @brief Constructs a response with default HTTP state.
     *
     * @details
     * Initializes the underlying Vix HTTP response using
     * its default constructor.
     *
     * No file response, SSE body, or completion callback
     * is explicitly configured.
     *
     * @note
     * The initial HTTP status and other default wire
     * properties follow vix::http::Response.
     */
    Response() = default;

    /**
     * @brief Constructs a Response from an existing Vix response.
     *
     * @details
     * Moves an existing vix::http::Response into the
     * Rix response wrapper.
     *
     * This allows application code to use a response
     * constructed through the underlying Vix HTTP API.
     *
     * @param value
     *   Vix HTTP response whose state is transferred
     *   into this object.
     *
     * @note
     * The constructor is explicit to prevent implicit
     * conversions from vix::http::Response.
     *
     * @note
     * Auxiliary file, SSE, and completion metadata
     * are not supplied through this constructor.
     */
    explicit Response(vix::http::Response value)
        : value_(std::move(value))
    {
    }

    /**
     * @brief Sets the HTTP response status code.
     *
     * @details
     * Updates the status code associated with the
     * underlying HTTP response.
     *
     * The response-processing implementation also
     * determines the corresponding reason phrase
     * when applicable.
     *
     * Certain HTTP statuses do not permit a response
     * body. The response implementation must respect
     * those restrictions when configuring body data.
     *
     * @param code
     *   HTTP response status code.
     *
     * @return
     *   Reference to this Response for method chaining.
     *
     * @par Example
     * @code{.cpp}
     * rix::Response response;
     * response.status(404).text("Not Found");
     * @endcode
     *
     * @note
     * The published Rix implementation validates status
     * codes and rejects values outside 200 through 599.
     *
     * @see status_code()
     * @see created()
     * @see no_content()
     * @see not_modified()
     */
    Response &status(unsigned code);

    /**
     * @brief Returns the configured HTTP status code.
     *
     * @details
     * Reads the current status code from the underlying
     * Vix HTTP response.
     *
     * @return
     *   Current numeric HTTP response status code.
     *
     * @see status()
     */
    [[nodiscard]]
    unsigned status_code() const noexcept
    {
      return value_.status_code;
    }

    /**
     * @brief Sets the response status to 201 Created.
     *
     * @details
     * Convenience function equivalent to status(201).
     *
     * HTTP 201 indicates that a request resulted in
     * the creation of one or more resources.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.created().json(
     *     "id", 42,
     *     "created", true
     * );
     * @endcode
     *
     * @see status()
     */
    Response &created()
    {
      return status(201);
    }

    /**
     * @brief Sets the response status to 204 No Content.
     *
     * @details
     * Convenience function equivalent to status(204).
     *
     * HTTP 204 indicates successful request processing
     * without a response body.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.no_content();
     * @endcode
     *
     * @warning
     * A 204 response must not contain a message body.
     *
     * @see status()
     */
    Response &no_content()
    {
      return status(204);
    }

    /**
     * @brief Sets the response status to 304 Not Modified.
     *
     * @details
     * Convenience function equivalent to status(304).
     *
     * HTTP 304 is used with conditional requests to
     * indicate that the requested representation has
     * not changed under the supplied conditions.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.not_modified();
     * @endcode
     *
     * @warning
     * A 304 response does not include a message body.
     *
     * @note
     * Applications must evaluate the relevant conditional
     * request headers before choosing this status.
     *
     * @see status()
     */
    Response &not_modified()
    {
      return status(304);
    }

    /**
     * @brief Sets an HTTP response header.
     *
     * @details
     * Configures a named HTTP header in the underlying
     * response.
     *
     * Header values are supplied as owning strings.
     *
     * The header-processing implementation determines
     * how existing headers with matching names are handled.
     *
     * @param name
     *   HTTP response header name.
     *
     * @param value
     *   Header field value.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.header(
     *     "Cache-Control",
     *     "no-store"
     * );
     * @endcode
     *
     * @warning
     * Header names and values must satisfy HTTP syntax
     * requirements. Untrusted data must not be allowed
     * to introduce malformed headers.
     *
     * @note
     * Use cookie() or delete_cookie() for Set-Cookie
     * operations rather than assuming generic header
     * replacement supports multiple cookies.
     *
     * @see header_value()
     * @see cookie()
     */
    Response &header(
        std::string name,
        std::string value);

    /**
     * @brief Retrieves a configured response header value.
     *
     * @details
     * Looks up a response header by name and returns
     * a non-owning view of its value.
     *
     * @param name
     *   HTTP response header name to find.
     *
     * @return
     *   A string view representing the retrieved value.
     *
     * @par Lifetime
     * The returned view refers to storage owned by the
     * underlying response.
     *
     * Subsequent header mutations or destruction of
     * the Response may invalidate the view.
     *
     * @note
     * An empty string view alone does not establish
     * whether a header is absent or has an empty value.
     *
     * @see header()
     */
    [[nodiscard]]
    std::string_view header_value(
        std::string_view name) const noexcept;

    /**
     * @brief Configures a plain-text response body.
     *
     * @details
     * Assigns text to the underlying HTTP response
     * body and configures the text response media type.
     *
     * The published implementation uses:
     * "text/plain; charset=utf-8".
     *
     * The text is copied into response-owned storage.
     *
     * @param value
     *   Text content to include in the HTTP response.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.status(200)
     *         .text("Hello from Rix");
     * @endcode
     *
     * @par Body restrictions
     * A text body is incompatible with HTTP statuses
     * that prohibit message-body content.
     *
     * @note
     * The function receives a string view but does not
     * require the caller's text storage to remain alive
     * after the content has been copied.
     *
     * @see json()
     * @see status()
     */
    Response &text(std::string_view value);

    /**
     * @brief Serializes a JSON value into the response body.
     *
     * @details
     * Converts the supplied Json value to JSON text
     * and stores the serialized representation in
     * the underlying HTTP response body.
     *
     * The response media type is configured as
     * "application/json".
     *
     * The serialized body is owned by the Response.
     *
     * @param value
     *   JSON value to serialize.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * rix::Json data = rix::json(
     *     "success", true,
     *     "count", 3
     * );
     *
     * response.json(data);
     * @endcode
     *
     * @par Error handling
     * JSON serialization may throw exceptions when
     * serialization or allocation fails.
     *
     * Body configuration is also subject to the
     * current HTTP status.
     *
     * @note
     * JSON serialization does not validate application
     * data against a JSON schema.
     *
     * @see Json
     * @see text()
     */
    Response &json(const Json &value);

    /**
     * @brief Configures a file as the HTTP response body.
     *
     * @details
     * Associates a filesystem path and declared media
     * type with the Response.
     *
     * The file is represented by FileBody metadata,
     * allowing the server's response-processing layer
     * to perform file transmission.
     *
     * Configuring a file is separate from opening
     * and transmitting its contents.
     *
     * @param path
     *   Filesystem path identifying the response file.
     *
     * @param content_type
     *   Media type advertised for the file.
     *   Defaults to "application/octet-stream".
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * response.file(
     *     "/var/lib/myapp/reports/report.pdf",
     *     "application/pdf"
     * );
     * @endcode
     *
     * @par Error handling
     * Invalid file-response configuration may be rejected.
     *
     * The published implementation rejects an empty path.
     * File opening and transmission may fail later,
     * when the server processes the response.
     *
     * @warning
     * File access must be authorized by the application.
     * A client-provided path must not be used without
     * appropriate validation and confinement.
     *
     * @note
     * Selecting a file does not transfer ownership of
     * the filesystem object or authorize its deletion.
     *
     * @see FileBody
     * @see file_body()
     */
    Response &file(
        std::string path,
        std::string content_type =
            "application/octet-stream");

    /**
     * @brief Configures a Server-Sent Events response.
     *
     * @details
     * Associates an SSE producer and its configuration
     * with the response.
     *
     * Server-Sent Events provide a mechanism for
     * transmitting a sequence of events from an HTTP
     * server to a client over an HTTP response.
     *
     * The SSE producer supplies application events
     * according to the interface defined by Rix.
     *
     * Actual event framing, transmission, cancellation,
     * and connection management are performed by the
     * SSE delivery implementation.
     *
     * @param producer
     *   SSE producer used to supply events.
     *
     * @param options
     *   SSE configuration options.
     *   Defaults to SseOptions{}.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Ownership
     * The producer is supplied by value and is passed
     * to the response configuration implementation.
     *
     * @note
     * An SSE response is not equivalent to a buffered
     * JSON or plain-text response.
     *
     * @warning
     * Application code must respect the SSE producer's
     * lifetime and cancellation contract.
     *
     * @see SseProducer
     * @see SseOptions
     * @see take_sse()
     */
    Response &sse(
        SseProducer producer,
        SseOptions options = {});

    /**
     * @brief Adds an HTTP cookie to the response.
     *
     * @details
     * Configures a response cookie using its name,
     * value, and cookie attributes.
     *
     * CookieOptions controls attributes such as:
     * - Path and domain scope.
     * - Expiration and maximum age.
     * - Secure and HttpOnly flags.
     * - SameSite policy.
     *
     * Cookies are communicated to HTTP clients through
     * Set-Cookie response header fields.
     *
     * @param name
     *   Name of the cookie.
     *
     * @param value
     *   Value associated with the cookie.
     *
     * @param options
     *   Cookie attributes.
     *   Defaults to CookieOptions{}.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * rix::CookieOptions options;
     * options.http_only = true;
     * options.secure = true;
     * options.same_site = rix::SameSite::Lax;
     *
     * response.cookie(
     *     "session",
     *     "session-token",
     *     options
     * );
     * @endcode
     *
     * @warning
     * Cookie values and attributes must be configured
     * according to the application's security policy.
     *
     * Cookie storage does not establish authentication.
     * Session identifiers must be generated and verified
     * using appropriate application security mechanisms.
     *
     * @see CookieOptions
     * @see delete_cookie()
     */
    Response &cookie(
        std::string name,
        std::string value,
        CookieOptions options = {});

    /**
     * @brief Configures an HTTP cookie deletion response.
     *
     * @details
     * Requests deletion of a browser cookie using
     * the supplied cookie name and attributes.
     *
     * Cookie deletion is communicated through HTTP
     * response cookie information.
     *
     * Browser behavior depends on the cookie's identity
     * and the applicable cookie-processing rules.
     *
     * @param name
     *   Name of the cookie to delete.
     *
     * @param options
     *   Cookie attributes used for the deletion.
     *   Defaults to CookieOptions{}.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Example
     * @code{.cpp}
     * rix::CookieOptions options;
     * options.path = "/";
     *
     * response.delete_cookie("session", options);
     * @endcode
     *
     * @note
     * Cookie deletion may require matching the path
     * and domain attributes used when the original
     * cookie was created.
     *
     * @warning
     * Requesting cookie deletion does not revoke
     * server-side sessions or credentials.
     *
     * @see cookie()
     * @see CookieOptions
     */
    Response &delete_cookie(
        std::string name,
        CookieOptions options = {});

    /**
     * @brief Registers a callback for successful response completion.
     *
     * @details
     * Associates a callback with this response.
     *
     * The delivery implementation invokes the callback
     * once only after the complete response has been
     * sent successfully.
     *
     * The callback is not a mechanism for modifying
     * the response currently being delivered.
     *
     * @param callback
     *   Callable to invoke after successful delivery.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Callback ownership
     * The supplied callback is moved into the Response.
     *
     * Registering another callback replaces the
     * previously stored callback.
     *
     * @par Example
     * @code{.cpp}
     * response.on_complete([]()
     * {
     *   // Perform a short post-delivery action.
     * });
     * @endcode
     *
     * @par Failure isolation
     * Callback failures must not change the result
     * of an HTTP exchange that has already completed.
     *
     * @warning
     * The callback should execute quickly and must
     * not throw exceptions.
     *
     * Do not use it for long-running or blocking work
     * that could delay server progress.
     *
     * @note
     * The callback is conditional on successful
     * response delivery, not merely on successful
     * response construction.
     *
     * @see take_completion()
     */
    Response &on_complete(
        std::function<void()> callback)
    {
      completion_ = std::move(callback);
      return *this;
    }

    /**
     * @brief Constructs and configures a JSON object response.
     *
     * @details
     * Convenience overload that creates a JSON object
     * from alternating key-value arguments.
     *
     * The object is constructed using rix::json()
     * and then serialized through json(const Json&).
     *
     * The supplied arguments must form complete
     * key-value pairs.
     *
     * @tparam Key
     *   Type of the first object member name.
     *
     * @tparam Value
     *   Type of the first object member value.
     *
     * @tparam Rest
     *   Types of the remaining arguments.
     *
     * @param key
     *   First JSON object member name.
     *
     * @param value
     *   Value associated with the first member.
     *
     * @param rest
     *   Additional alternating keys and values.
     *
     * @return
     *   Reference to this Response.
     *
     * @par Compile-time requirements
     * The underlying rix::json() factory requires
     * complete key-value pairs.
     *
     * Keys must be constructible as std::string,
     * and values must be compatible with Json.
     *
     * @par Example
     * @code{.cpp}
     * response.status(200).json(
     *     "success", true,
     *     "message", "Operation completed",
     *     "count", 3
     * );
     * @endcode
     *
     * @note
     * This overload does not create a new JSON
     * representation. It delegates to the existing
     * Rix JSON construction and serialization APIs.
     *
     * @see Json
     * @see rix::json()
     */
    template <class Key, class Value, class... Rest>
    Response &json(
        Key &&key,
        Value &&value,
        Rest &&...rest)
    {
      return json(
          rix::json(
              std::forward<Key>(key),
              std::forward<Value>(value),
              std::forward<Rest>(rest)...));
    }

    /**
     * @brief Extracts the underlying Vix HTTP response.
     *
     * @details
     * Moves the owned vix::http::Response out of
     * the Rix response wrapper.
     *
     * This operation is rvalue-qualified and is
     * intended for transferring the underlying
     * HTTP response to the delivery infrastructure.
     *
     * @return
     *   The underlying vix::http::Response,
     *   transferred by move.
     *
     * @par Example
     * @code{.cpp}
     * rix::Response response;
     * response.text("Hello");
     *
     * auto wire = std::move(response).take();
     * @endcode
     *
     * @note
     * This operation extracts the underlying HTTP
     * response, not the auxiliary file, SSE, or
     * completion metadata.
     *
     * @warning
     * The response's underlying value has been
     * moved from after this operation.
     *
     * @see file_body()
     * @see take_sse()
     * @see take_completion()
     */
    [[nodiscard]]
    vix::http::Response take() &&
    {
      return std::move(value_);
    }

    /**
     * @brief Returns the configured file response metadata.
     *
     * @details
     * Provides access to the FileBody associated
     * with this Response, when one is configured.
     *
     * @return
     *   Pointer to the stored FileBody, or nullptr
     *   when no file body is configured.
     *
     * @par Lifetime
     * The pointer refers to storage owned by
     * this Response instance.
     *
     * It must not be retained after the storage
     * is replaced, reset, or destroyed.
     *
     * @see FileBody
     * @see file()
     */
    [[nodiscard]]
    const FileBody *file_body() const noexcept
    {
      return file_ ? &*file_ : nullptr;
    }

    /**
     * @brief Extracts the configured SSE response body.
     *
     * @details
     * Moves the optional SSE body configuration
     * from this Response.
     *
     * The operation is rvalue-qualified.
     *
     * @return
     *   An optional SseBody containing the moved
     *   SSE configuration, if one was present.
     *
     * @note
     * The underlying HTTP response is not
     * extracted by this operation.
     *
     * @see sse()
     * @see take()
     */
    [[nodiscard]]
    std::optional<SseBody> take_sse() &&
    {
      return std::move(sse_);
    }

    /**
     * @brief Extracts the response completion callback.
     *
     * @details
     * Moves the stored completion callback out
     * of the Response.
     *
     * The callback may then be managed and invoked
     * by the server's delivery infrastructure.
     *
     * @return
     *   The stored std::function<void()>, moved
     *   from the Response.
     *
     * @par Invocation
     * Extracting the callback does not execute it.
     *
     * Its invocation remains subject to the
     * successful-delivery contract of on_complete().
     *
     * @see on_complete()
     */
    [[nodiscard]]
    std::function<void()> take_completion() &&
    {
      return std::move(completion_);
    }

  private:
    /**
     * @brief Underlying HTTP response owned by Rix.
     *
     * Stores the response status, headers, and
     * buffered HTTP body.
     */
    vix::http::Response value_{};

    /**
     * @brief Optional metadata for file response delivery.
     */
    std::optional<FileBody> file_{};

    /**
     * @brief Optional SSE response body configuration.
     */
    std::optional<SseBody> sse_{};

    /**
     * @brief Callback associated with successful delivery.
     */
    std::function<void()> completion_{};
  };

} // namespace rix

#endif // RIX_RESPONSE_HPP
