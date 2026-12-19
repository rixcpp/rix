#if !defined(RIX_CORS_HPP)
#define RIX_CORS_HPP

/**
 * @file Cors.hpp
 * @brief Cross-Origin Resource Sharing (CORS) middleware for Rix.
 *
 * @details
 * Provides the configuration and middleware interface for controlling
 * cross-origin HTTP access to resources served by a Rix application.
 *
 * Cross-Origin Resource Sharing (CORS) is an HTTP-based mechanism that
 * allows servers to indicate which origins may access their resources
 * from web browsers.
 *
 * A web origin is defined by its scheme, hostname, and port.
 * For example, https://example.com and https://example.com:8443
 * represent different origins.
 *
 * This header provides:
 * - CorsPolicy: Configuration of allowed origins, methods, headers,
 *   credentials, and preflight caching.
 * - cors(): Factory function for creating CORS middleware.
 *
 * @note
 * CORS is enforced primarily by web browsers. It is not an
 * authentication or authorization mechanism and does not prevent
 * direct requests from non-browser HTTP clients.
 *
 * @see CorsPolicy
 * @see cors()
 */

#include <rix/Router.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rix
{
  /**
   * @brief Defines the cross-origin access policy for an application.
   *
   * @details
   * CorsPolicy specifies which origins, HTTP methods, and request
   * headers are permitted by the CORS configuration.
   *
   * It also controls whether credentialed cross-origin requests
   * are supported, which response headers may be exposed to
   * browser scripts, and how long preflight results may be cached.
   *
   * A CORS preflight is an HTTP OPTIONS request sent by a browser
   * to determine whether a subsequent cross-origin request is
   * permitted.
   *
   * @par Default configuration
   * A default-constructed policy has:
   * - Empty origin, method, and header lists.
   * - Empty exposed-header list.
   * - Credential support disabled.
   * - No explicit preflight cache duration.
   *
   * The handling of empty lists is determined by the middleware
   * implementation.
   *
   * @par Example
   * @code{.cpp}
   * rix::CorsPolicy policy;
   *
   * policy.origins = {"https://example.com"};
   * policy.methods = {"GET", "POST"};
   * policy.headers = {"Content-Type", "Authorization"};
   * policy.exposed_headers = {"X-Request-Id"};
   * policy.credentials = true;
   * policy.max_age_seconds = 3600;
   *
   * auto middleware = rix::cors(policy);
   * @endcode
   *
   * @warning
   * CORS restrictions do not replace server-side authentication,
   * authorization, or request validation.
   *
   * @see cors()
   */
  struct CorsPolicy
  {
    /**
     * @brief Origins permitted by the CORS policy.
     *
     * @details
     * Each entry identifies an origin allowed to access resources
     * through cross-origin browser requests.
     *
     * An origin consists of a scheme, hostname, and optional port.
     * For example:
     * - https://example.com
     * - https://api.example.com
     * - http://localhost:3000
     *
     * Exact origin matching is the default behavior.
     *
     * The wildcard "*" may be used to allow any origin,
     * but only when credentials are disabled.
     *
     * @warning
     * Combining "*" with credentials enabled is invalid.
     *
     * @see credentials
     */
    std::vector<std::string> origins;

    /**
     * @brief HTTP methods permitted by the CORS policy.
     *
     * @details
     * Specifies the methods that may be advertised as allowed
     * for cross-origin requests.
     *
     * These methods correspond to the HTTP
     * Access-Control-Allow-Methods response header used
     * during CORS preflight processing.
     *
     * Example values include "GET", "POST", "PUT",
     * "PATCH", and "DELETE".
     *
     * @note
     * CORS method permissions do not create routes or replace
     * HTTP method restrictions enforced by the router.
     */
    std::vector<std::string> methods;

    /**
     * @brief Request headers permitted by the CORS policy.
     *
     * @details
     * Specifies the HTTP request headers that a browser may
     * use when making an allowed cross-origin request.
     *
     * These values correspond to the
     * Access-Control-Allow-Headers response header used
     * during preflight processing.
     *
     * Example values include:
     * - Content-Type
     * - Authorization
     * - X-Request-Id
     *
     * @note
     * This setting concerns request headers, not response headers.
     *
     * @see exposed_headers
     */
    std::vector<std::string> headers;

    /**
     * @brief Response headers exposed to browser scripts.
     *
     * @details
     * Specifies additional response headers that browser
     * JavaScript may access after a successful cross-origin
     * request.
     *
     * These values correspond to the
     * Access-Control-Expose-Headers response header.
     *
     * Browsers already expose certain CORS-safelisted
     * response headers without additional configuration.
     *
     * Example:
     * @code{.cpp}
     * policy.exposed_headers = {
     *   "X-Request-Id",
     *   "X-RateLimit-Remaining"
     * };
     * @endcode
     *
     * @see headers
     */
    std::vector<std::string> exposed_headers;

    /**
     * @brief Enables support for credentialed CORS requests.
     *
     * @details
     * Indicates whether the CORS policy permits browser
     * requests that use credentials, such as cookies
     * or HTTP authentication information.
     *
     * When enabled, the server may advertise credential
     * support using the Access-Control-Allow-Credentials
     * response header.
     *
     * Defaults to false.
     *
     * @warning
     * Credentialed CORS requests cannot use the wildcard
     * "*" as the allowed origin.
     *
     * @note
     * Enabling this option does not authenticate users,
     * issue cookies, or automatically include credentials
     * in requests made by browser clients.
     *
     * @see origins
     */
    bool credentials{};

    /**
     * @brief Maximum duration for caching CORS preflight results.
     *
     * @details
     * Specifies the requested preflight cache lifetime,
     * expressed in seconds.
     *
     * This value corresponds to the HTTP
     * Access-Control-Max-Age response header.
     *
     * For example, a value of 3600 requests caching
     * of the preflight result for one hour.
     *
     * When std::nullopt, no explicit cache duration
     * is configured through this option.
     *
     * @note
     * Browsers may impose their own maximum cache duration
     * regardless of the configured value.
     */
    std::optional<std::uint32_t> max_age_seconds;
  };

  /**
   * @brief Creates middleware for handling CORS requests.
   *
   * @details
   * Constructs a middleware component using the supplied
   * cross-origin access policy.
   *
   * The policy defines the origins, methods, request headers,
   * exposed response headers, credential permissions, and
   * preflight cache duration used by the CORS middleware.
   *
   * The policy is passed by value, allowing callers to
   * provide either an existing policy object or a temporary.
   *
   * @param policy
   *   CORS configuration used to construct the middleware.
   *
   * @return
   *   A Middleware object configured with the supplied policy.
   *
   * @throws std::invalid_argument
   *   If the supplied policy is invalid, including an origin
   *   wildcard combined with enabled credentials.
   *
   * @par Example
   * @code{.cpp}
   * rix::CorsPolicy policy;
   * policy.origins = {"https://example.com"};
   * policy.methods = {"GET", "POST"};
   * policy.headers = {"Content-Type"};
   *
   * auto middleware = rix::cors(policy);
   * @endcode
   *
   * @warning
   * CORS is a browser access-control mechanism. Applications
   * must independently enforce authentication, authorization,
   * and other server-side security requirements.
   *
   * @see CorsPolicy
   */
  [[nodiscard]] Middleware cors(CorsPolicy policy);

} // namespace rix

#endif // RIX_CORS_HPP
