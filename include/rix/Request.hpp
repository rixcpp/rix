#if !defined(RIX_REQUEST_HPP)
#define RIX_REQUEST_HPP

/**
 * @file Request.hpp
 * @brief HTTP request access, routing parameters, body processing,
 *        and request-local context for Rix.
 *
 * @details
 * Defines the Request interface used by Rix applications to
 * inspect and process incoming HTTP requests.
 *
 * Request provides access to:
 * - HTTP methods, targets, and paths.
 * - Query parameters and route parameters.
 * - HTTP headers and cookies.
 * - Buffered request bodies and JSON values.
 * - Streaming request-body operations.
 * - File uploads and multipart form data.
 * - Request-local application context.
 *
 * @par Ownership and lifetime
 * Request is a non-owning view over the underlying Vix HTTP
 * request and the routing parameters associated with it.
 *
 * It may also reference a StreamExchange object and a borrowed
 * view of the methods available for a matched route.
 *
 * The referenced objects and data must remain valid throughout
 * their use by Request.
 *
 * @par Buffered and streaming requests
 * Buffered request bodies can be inspected through body()
 * and interpreted as JSON through json_body().
 *
 * Streaming requests provide incremental body consumption
 * through read_body(), file transfer through save_to(),
 * and multipart processing through multipart().
 *
 * @par Security
 * Request data originates from HTTP clients and must be
 * treated as untrusted input.
 *
 * Applications remain responsible for validating request
 * parameters, headers, cookies, and uploaded data.
 *
 * @see Request
 * @see Json
 * @see MultipartForm
 * @see StreamExchange
 */

#include <rix/Json.hpp>
#include <rix/Stream.hpp>
#include <rix/Multipart.hpp>

#include <vix/http/Http.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rix
{
  /**
   * @brief Provides access to an incoming HTTP request.
   *
   * @details
   * Request is the request-facing interface used by Rix
   * handlers and middleware components.
   *
   * It exposes information from the underlying Vix HTTP
   * request while providing convenience operations for
   * route parameters, query values, cookies, JSON bodies,
   * streaming transfers, and application-specific context.
   *
   * @par Request information
   * The interface provides access to the HTTP method,
   * request target, URL path, query parameters, route
   * parameters, and headers.
   *
   * @par Body processing
   * Buffered request data can be examined as bytes through
   * body() or parsed as JSON through json_body().
   *
   * Streaming request bodies can be consumed incrementally
   * through read_body(), written to a destination file
   * through save_to(), or parsed as multipart form data
   * through multipart().
   *
   * @par Request-local context
   * Applications can associate JSON values with a Request
   * using set() and retrieve them using context().
   *
   * This allows middleware and handlers operating on the
   * same Request instance to exchange contextual data.
   *
   * @par Ownership
   * Request stores references to its underlying HTTP request
   * and route-parameter collection.
   *
   * An optional StreamExchange pointer and an optional
   * string view of allowed methods are also borrowed.
   *
   * Request does not own these external resources.
   *
   * Its context storage, however, belongs to the Request
   * instance.
   *
   * @par Thread safety
   * Request does not expose a general thread-safety guarantee.
   * Concurrent mutation and access to request-local context
   * require appropriate application-level synchronization.
   *
   * @warning
   * References, pointers, and string views obtained from
   * this interface must not be used after their underlying
   * storage becomes invalid.
   *
   * @warning
   * Request values must not be assumed safe or validated
   * merely because they were successfully parsed.
   *
   * @see Json
   * @see MultipartOptions
   * @see MultipartForm
   * @see StreamExchange
   */
  class Request
  {
  public:
    /**
     * @brief Constructs a request view over existing HTTP data.
     *
     * @details
     * Initializes a Request from an existing Vix HTTP request,
     * a collection of matched route parameters, and optional
     * streaming and route-method information.
     *
     * The constructor does not copy the underlying request
     * or the route-parameter collection.
     *
     * Instead, it retains references to these objects.
     *
     * If supplied, the StreamExchange pointer and the
     * allowed-methods string view are also retained
     * without taking ownership of their storage.
     *
     * @param value
     *   Underlying Vix HTTP request to expose.
     *
     * @param params
     *   Collection of route-parameter name-value pairs.
     *
     * @param stream
     *   Optional streaming exchange associated with
     *   the request. Defaults to nullptr.
     *
     * @param allowed_methods
     *   Borrowed view containing method information
     *   for the matched path during application dispatch.
     *   Defaults to an empty view.
     *
     * @pre
     * The referenced HTTP request and parameter collection
     * must remain alive while Request accesses them.
     *
     * @note
     * Supplying a non-null stream enables the streaming
     * operations exposed by this interface.
     *
     * @warning
     * The caller must preserve the lifetime of every
     * borrowed object and character sequence.
     */
    Request(
        const vix::http::Request &value,
        const std::vector<std::pair<
            std::string, std::string>> &params,
        StreamExchange *stream = nullptr,
        std::string_view allowed_methods = {})
        : value_(value),
          params_(params),
          stream_(stream),
          allowed_methods_(allowed_methods)
    {
    }

    /**
     * @brief Returns the HTTP request method.
     *
     * @details
     * Provides the method associated with the incoming
     * HTTP request.
     *
     * Common methods include GET, POST, PUT, PATCH,
     * DELETE, HEAD, and OPTIONS.
     *
     * @return
     *   A non-owning string view of the request method.
     *
     * @note
     * The returned view refers to storage owned by
     * the underlying Vix HTTP request.
     */
    [[nodiscard]]
    std::string_view method() const noexcept
    {
      return value_.method;
    }

    /**
     * @brief Returns method information for the matched path.
     *
     * @details
     * Provides the methods available for the matched path
     * during Rix application dispatch.
     *
     * This information can be useful when constructing
     * responses for unsupported HTTP methods.
     *
     * The value is supplied when the Request is constructed.
     * Request does not compute the available methods itself.
     *
     * @return
     *   A borrowed string view containing the supplied
     *   allowed-methods information.
     *
     * @note
     * An empty view may indicate that no method information
     * was supplied.
     *
     * @warning
     * The returned view depends on the lifetime of the
     * character storage supplied to the constructor.
     *
     * @see method()
     */
    [[nodiscard]]
    std::string_view allowed_methods() const noexcept
    {
      return allowed_methods_;
    }

    /**
     * @brief Returns the original HTTP request target.
     *
     * @details
     * Provides the request target as represented by the
     * underlying Vix HTTP request.
     *
     * For a typical origin-form request, the target may
     * include both a path and a query string.
     *
     * @par Example
     * @code{.cpp}
     * // Request target: /users?page=2
     *
     * auto target = request.target();
     * // target == "/users?page=2"
     * @endcode
     *
     * @return
     *   A non-owning view of the HTTP request target.
     *
     * @see path()
     * @see query()
     */
    [[nodiscard]]
    std::string_view target() const noexcept
    {
      return value_.target;
    }

    /**
     * @brief Returns the path component of the request target.
     *
     * @details
     * Extracts the path portion of the request target,
     * excluding the query string introduced by '?'.
     *
     * The returned value references the existing request
     * target storage rather than constructing a new string.
     *
     * @par Example
     * @code{.cpp}
     * // Request target: /products/42?details=true
     *
     * auto path = request.path();
     * // path == "/products/42"
     * @endcode
     *
     * @return
     *   A non-owning view of the request path.
     *
     * @note
     * This accessor does not, by itself, establish that
     * the returned path has been normalized or validated.
     *
     * @see target()
     * @see query()
     */
    [[nodiscard]]
    std::string_view path() const noexcept;

    /**
     * @brief Retrieves a query parameter as a string view.
     *
     * @details
     * Looks up a named parameter in the query component
     * of the HTTP request target.
     *
     * This convenience interface returns a string view.
     *
     * Because an empty view can represent either an absent
     * value or an empty value, callers that need to distinguish
     * these states should use query_value().
     *
     * @param name
     *   Name of the query parameter to retrieve.
     *
     * @return
     *   The associated value when available, or an
     *   empty view when no value is returned.
     *
     * @par Example
     * @code{.cpp}
     * // Request target: /search?q=compiler
     *
     * auto value = request.query("q");
     * // value == "compiler"
     * @endcode
     *
     * @note
     * The result is non-owning and must not outlive
     * the underlying request storage.
     *
     * @see query_value()
     */
    [[nodiscard]]
    std::string_view query(
        std::string_view name) const noexcept;

    /**
     * @brief Retrieves a query parameter with presence information.
     *
     * @details
     * Provides an optional query parameter value.
     *
     * Unlike query(), the optional return type allows
     * callers to distinguish a missing parameter from
     * a present parameter containing an empty string.
     *
     * @param name
     *   Name of the query parameter to retrieve.
     *
     * @return
     *   An optional non-owning string view containing
     *   the parameter value when present.
     *
     * @par Example
     * @code{.cpp}
     * auto page = request.query_value("page");
     *
     * if (!page)
     * {
     *   // Parameter was not found.
     * }
     * else if (page->empty())
     * {
     *   // Parameter is present with an empty value.
     * }
     * else
     * {
     *   // Inspect and validate the supplied value.
     * }
     * @endcode
     *
     * @note
     * Presence does not imply that the parameter's
     * value is valid for application use.
     *
     * @see query()
     */
    [[nodiscard]]
    std::optional<std::string_view> query_value(
        std::string_view name) const noexcept;

    /**
     * @brief Retrieves a named route parameter.
     *
     * @details
     * Looks up a parameter extracted from the route
     * that matched the incoming request.
     *
     * Route parameters are supplied to Request through
     * the parameter collection passed to its constructor.
     *
     * @param name
     *   Name of the route parameter.
     *
     * @return
     *   The route parameter value when available,
     *   or an empty view otherwise.
     *
     * @par Example
     * @code{.cpp}
     * // For a matching route such as /users/:id
     * // and a request path /users/42:
     *
     * auto id = request.param("id");
     * // id == "42"
     * @endcode
     *
     * @note
     * Route parameters are client-controlled input.
     * Applications must validate them before use.
     *
     * @see param_value()
     */
    [[nodiscard]]
    std::string_view param(
        std::string_view name) const noexcept;

    /**
     * @brief Retrieves a route parameter with presence information.
     *
     * @details
     * Looks up a route parameter and returns an optional
     * view of its value.
     *
     * The optional result allows applications to distinguish
     * an absent parameter from an available parameter
     * whose value is empty.
     *
     * @param name
     *   Name of the route parameter.
     *
     * @return
     *   An optional non-owning view containing the
     *   parameter value when present.
     *
     * @par Example
     * @code{.cpp}
     * auto id = request.param_value("id");
     *
     * if (id)
     * {
     *   // Validate the route parameter.
     * }
     * @endcode
     *
     * @see param()
     */
    [[nodiscard]]
    std::optional<std::string_view> param_value(
        std::string_view name) const noexcept;

    /**
     * @brief Retrieves an HTTP request header.
     *
     * @details
     * Looks up a named HTTP header in the underlying
     * request's header collection.
     *
     * The returned value references the original
     * request storage.
     *
     * @param name
     *   Name of the HTTP header to retrieve.
     *
     * @return
     *   A non-owning view of the matching header value,
     *   or an empty view when no value is returned.
     *
     * @par Example
     * @code{.cpp}
     * auto content_type = request.header("Content-Type");
     * @endcode
     *
     * @warning
     * HTTP header values are untrusted input.
     * They must be validated before controlling
     * security-sensitive application behavior.
     *
     * @see cookie()
     */
    [[nodiscard]]
    std::string_view header(
        std::string_view name) const noexcept;

    /**
     * @brief Retrieves a cookie from the incoming request.
     *
     * @details
     * Searches the request's Cookie header information
     * for a cookie with the specified name.
     *
     * The first syntactically valid matching cookie
     * is returned.
     *
     * The returned value is not decoded.
     *
     * @param name
     *   Name of the cookie to retrieve.
     *
     * @return
     *   An optional string view containing the first
     *   valid matching cookie value, or std::nullopt
     *   when no matching value is available.
     *
     * @par Example
     * @code{.cpp}
     * auto session = request.cookie("session");
     *
     * if (session)
     * {
     *   // Validate the cookie before using it.
     * }
     * @endcode
     *
     * @note
     * The value is returned without decoding.
     * Applications requiring a particular encoding
     * must handle that representation explicitly.
     *
     * @warning
     * Cookie values are controlled by the client and
     * must not be treated as authenticated or trusted.
     *
     * @see header()
     */
    [[nodiscard]]
    std::optional<std::string_view> cookie(
        std::string_view name) const noexcept;

    /**
     * @brief Returns the buffered HTTP request body.
     *
     * @details
     * Provides a read-only byte view of the body stored
     * in the underlying Vix HTTP request.
     *
     * The body's byte storage is exposed through
     * std::string_view without allocating a new string.
     *
     * The data is not guaranteed to be textual or
     * null-terminated.
     *
     * @return
     *   A non-owning view of the buffered request body.
     *
     * @par Example
     * @code{.cpp}
     * auto content = request.body();
     *
     * // Inspect the buffered body.
     * @endcode
     *
     * @note
     * For streaming request bodies, use read_body()
     * instead of assuming the complete body has been
     * buffered in memory.
     *
     * @warning
     * The view becomes invalid when the underlying
     * HTTP request body storage is destroyed or
     * otherwise invalidated.
     *
     * @see json_body()
     * @see read_body()
     */
    [[nodiscard]]
    std::string_view body() const noexcept
    {
      return {
          reinterpret_cast<const char *>(
              value_.body.data()),
          value_.body.size()};
    }

    /**
     * @brief Parses the buffered request body as JSON.
     *
     * @details
     * Attempts to interpret the buffered request body
     * as a JSON value using the Json implementation.
     *
     * This function is a convenience operation for
     * applications receiving JSON request bodies.
     *
     * @return
     *   An optional Json containing the parsed value
     *   on success, or std::nullopt when parsing fails.
     *
     * @par Example
     * @code{.cpp}
     * auto data = request.json_body();
     *
     * if (!data)
     * {
     *   // Handle invalid or unavailable JSON.
     * }
     * else
     * {
     *   // Inspect the parsed JSON value.
     * }
     * @endcode
     *
     * @note
     * A syntactically valid JSON value is not necessarily
     * valid according to an application's data model.
     *
     * @note
     * A successful parse can produce any valid JSON
     * type, not only an object.
     *
     * @see Json
     * @see body()
     */
    [[nodiscard]]
    std::optional<Json> json_body() const;

    /**
     * @brief Indicates whether the request has a streaming exchange.
     *
     * @details
     * Reports whether Request was constructed with a
     * non-null StreamExchange pointer.
     *
     * @return
     *   true when a streaming exchange is associated
     *   with the request; otherwise false.
     *
     * @note
     * This accessor checks the presence of a streaming
     * exchange. It does not indicate whether the body
     * has already been completely consumed.
     *
     * @see read_body()
     * @see stream_chunk_limit()
     */
    [[nodiscard]]
    bool streaming() const noexcept
    {
      return stream_ != nullptr;
    }

    /**
     * @brief Returns the configured streaming chunk size limit.
     *
     * @details
     * Queries the maximum chunk size exposed by the
     * associated StreamExchange.
     *
     * When no streaming exchange is associated with
     * the request, this function returns zero.
     *
     * @return
     *   The streaming chunk limit in bytes, or zero
     *   for a non-streaming request.
     *
     * @note
     * This is a per-operation chunk limit, not the
     * maximum total HTTP request-body size.
     *
     * @see read_body()
     * @see streaming()
     */
    [[nodiscard]]
    std::size_t stream_chunk_limit() const noexcept
    {
      return stream_ ? stream_->chunk_limit() : 0;
    }

    /**
     * @brief Reads the next chunk of a streaming request body.
     *
     * @details
     * Reads request-body data from the associated
     * StreamExchange into the caller-provided buffer.
     *
     * The function returns a Vix StreamBodyChunk result
     * containing information about the completed read.
     *
     * The caller controls the destination buffer and
     * remains responsible for its storage.
     *
     * @param buffer
     *   Writable byte span used as the destination
     *   for the next body chunk.
     *
     * @return
     *   A successful result containing StreamBodyChunk
     *   information, or a Vix error if reading fails.
     *
     * @par Buffer requirements
     * The streaming implementation requires a non-empty
     * buffer whose size does not exceed the configured
     * streaming chunk limit.
     *
     * @par Error conditions
     * A non-streaming request returns the Vix HTTP
     * invalid_session_state error.
     *
     * Other failures may originate from streaming
     * configuration, cancellation, deadlines, or
     * network operations.
     *
     * @par Example
     * @code{.cpp}
     * if (request.streaming())
     * {
     *   std::byte buffer[4096];
     *
     *   auto result = request.read_body(buffer);
     *
     *   if (result)
     *   {
     *     auto chunk = result.take();
     *
     *     // Process chunk.bytes bytes.
     *     // chunk.end indicates the end of the body.
     *   }
     * }
     * @endcode
     *
     * @note
     * Reading consumes data from the streaming body.
     * Callers must not assume consumed data can be
     * read again.
     *
     * @see streaming()
     * @see stream_chunk_limit()
     * @see save_to()
     */
    [[nodiscard]]
    vix::Result<vix::http::StreamBodyChunk>
    read_body(std::span<std::byte> buffer)
    {
      if (!stream_)
        return vix::Error{
            vix::http::invalid_session_state,
            "request is not a streaming route"};

      return stream_->read_body(buffer);
    }

    /**
     * @brief Saves a streaming request body to a new file.
     *
     * @details
     * Consumes the streaming request body and writes its
     * contents to the specified filesystem destination.
     *
     * The destination must not already exist.
     *
     * The operation creates a new file rather than
     * overwriting an existing destination.
     *
     * Data is read incrementally from the request body
     * and written to the destination.
     *
     * @param path
     *   Filesystem path of the destination file.
     *
     * @return
     *   The number of body bytes successfully written
     *   on completion, or a Vix error on failure.
     *
     * @par File cleanup
     * If an upload fails after creating its destination,
     * the implementation attempts to remove the
     * incomplete file.
     *
     * A successfully completed upload leaves the
     * destination file under application control.
     *
     * @par Error conditions
     * The operation may fail when:
     * - The request is not streaming.
     * - The destination path is invalid.
     * - The destination already exists.
     * - File creation or writing fails.
     * - Body reception fails or is cancelled.
     * - File flushing or closing fails.
     *
     * @par Example
     * @code{.cpp}
     * auto saved = request.save_to(
     *     "/var/lib/myapp/uploads/upload.bin");
     *
     * if (saved)
     * {
     *   auto bytes = saved.take();
     *   // The upload completed successfully.
     * }
     * @endcode
     *
     * @warning
     * Never construct a destination path directly
     * from an untrusted client-provided filename.
     *
     * @note
     * The operation consumes the streaming body.
     * It cannot be treated as a repeatable read.
     *
     * @see read_body()
     * @see multipart()
     */
    [[nodiscard]]
    vix::Result<std::uint64_t> save_to(
        std::string_view path);

    /**
     * @brief Parses a streaming multipart/form-data request.
     *
     * @details
     * Provides a convenience interface for parsing a
     * multipart request body using parse_multipart().
     *
     * The request body is passed to the multipart parser
     * together with the supplied parsing options.
     *
     * On success, the result contains the parsed form
     * fields and uploaded file metadata.
     *
     * @param options
     *   Multipart parsing limits and file storage settings.
     *   Defaults to MultipartOptions{}.
     *
     * @return
     *   MultipartForm on successful parsing, or a
     *   Vix error if parsing fails.
     *
     * @par Example
     * @code{.cpp}
     * rix::MultipartOptions options;
     * options.storage_directory =
     *     "/var/lib/myapp/uploads";
     *
     * auto parsed = request.multipart(options);
     *
     * if (parsed)
     * {
     *   auto form = parsed.take();
     *
     *   for (const auto &file : form.files)
     *   {
     *     // Validate the uploaded file.
     *   }
     * }
     * @endcode
     *
     * @par File ownership
     * Files produced by a successful multipart parse
     * belong to the caller.
     *
     * The multipart parser's documented contract
     * requires files created during a failed parse
     * not to survive that failure.
     *
     * @warning
     * Uploaded filenames, content types, and field
     * values are untrusted client input.
     *
     * @note
     * Multipart parsing consumes the streaming body.
     *
     * @see MultipartOptions
     * @see MultipartForm
     * @see parse_multipart()
     */
    [[nodiscard]]
    vix::Result<MultipartForm> multipart(
        const MultipartOptions &options = {})
    {
      return parse_multipart(*this, options);
    }

    /**
     * @brief Stores a JSON value in the request-local context.
     *
     * @details
     * Associates a named JSON value with the Request.
     *
     * The context is owned by the Request instance
     * and can be used to exchange information between
     * middleware and handlers sharing that instance.
     *
     * If the specified key already exists, its
     * associated JSON value is replaced.
     *
     * @param key
     *   Name under which the value is stored.
     *
     * @param value
     *   JSON value to associate with the key.
     *
     * @par Example
     * @code{.cpp}
     * request.set("user_id", 42);
     * request.set("authenticated", true);
     * @endcode
     *
     * @note
     * Both arguments are accepted by value and
     * moved into the request context.
     *
     * @note
     * The context belongs to this Request instance
     * and is not a persistent session store.
     *
     * @see context()
     */
    void set(std::string key, Json value)
    {
      context_.insert_or_assign(
          std::move(key),
          std::move(value));
    }

    /**
     * @brief Retrieves a value from the request-local context.
     *
     * @details
     * Searches the request's context storage for
     * the specified key.
     *
     * If the key exists, the function returns a
     * pointer to its associated JSON value.
     *
     * If the key does not exist, nullptr is returned.
     *
     * @param key
     *   Name of the context entry to retrieve.
     *
     * @return
     *   A pointer to the stored Json value when found,
     *   or nullptr when the key is absent.
     *
     * @par Example
     * @code{.cpp}
     * const rix::Json *user =
     *     request.context("user_id");
     *
     * if (user)
     * {
     *   // Inspect the stored JSON value.
     * }
     * @endcode
     *
     * @par Lifetime
     * The returned pointer refers to context storage
     * owned by the Request.
     *
     * It must not be used after the corresponding
     * value or owning Request has been destroyed.
     *
     * Replacing an existing context value changes
     * the data observable through that entry.
     *
     * @note
     * The returned pointer is const and does not
     * permit mutation through this interface.
     *
     * @see set()
     */
    [[nodiscard]]
    const Json *context(
        std::string_view key) const
    {
      auto found = context_.find(std::string(key));

      return found == context_.end()
                 ? nullptr
                 : &found->second;
    }

  private:
    /**
     * @brief Borrowed reference to the underlying HTTP request.
     */
    const vix::http::Request &value_;

    /**
     * @brief Borrowed collection of matched route parameters.
     */
    const std::vector<std::pair<
        std::string, std::string>> &params_;

    /**
     * @brief JSON values owned by this request's context.
     */
    std::unordered_map<std::string, Json> context_;

    /**
     * @brief Optional borrowed streaming exchange.
     *
     * A null pointer identifies a request without an
     * associated streaming exchange.
     */
    StreamExchange *stream_{};

    /**
     * @brief Borrowed view of available HTTP methods.
     *
     * Method information is supplied during construction
     * and may be empty when unavailable.
     */
    std::string_view allowed_methods_{};
  };

} // namespace rix

#endif // RIX_REQUEST_HPP
