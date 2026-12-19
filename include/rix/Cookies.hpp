#if !defined(RIX_COOKIES_HPP)
#define RIX_COOKIES_HPP

/**
 * @file Cookies.hpp
 * @brief Configuration types for HTTP cookies.
 *
 * @details
 * Defines the options used to configure HTTP cookies,
 * including their scope, lifetime, security attributes,
 * and cross-site behavior.
 *
 * These types represent cookie configuration. They do
 * not themselves create HTTP headers or validate values.
 *
 * @see CookieOptions
 * @see SameSite
 */

#include <cstdint>
#include <optional>
#include <string>

namespace rix
{
  /**
   * @brief Defines the cross-site delivery policy of a cookie.
   *
   * @details
   * SameSite controls when a user agent may include
   * a cookie in cross-site HTTP requests.
   *
   * The behavior depends on the selected policy
   * and the user agent's implementation.
   */
  enum class SameSite
  {
    Unspecified, ///< No explicit SameSite policy requested.
    Lax,         ///< Allows certain cross-site navigations.
    Strict,      ///< Restricts the cookie to same-site requests.
    None         ///< Allows cross-site requests; requires Secure.
  };

  /**
   * @brief Configures the attributes of an HTTP cookie.
   *
   * @details
   * CookieOptions describes the scope, expiration,
   * security properties, and cross-site behavior
   * associated with a cookie.
   *
   * The structure stores configuration values.
   * Enforcement depends on the cookie serializer,
   * user agent, and HTTP security context.
   *
   * @par Default configuration
   * - Path: /
   * - Domain: unspecified
   * - Expiration: unspecified
   * - Maximum age: unspecified
   * - HttpOnly: enabled
   * - Secure: disabled
   * - SameSite: Lax
   *
   * @warning
   * Cookies containing sensitive session information
   * should normally be transmitted over HTTPS with
   * Secure enabled.
   *
   * @par Example
   * @code{.cpp}
   * rix::CookieOptions options;
   * options.http_only = true;
   * options.secure = true;
   * options.same_site = rix::SameSite::Strict;
   * options.max_age = 3600;
   * @endcode
   */
  struct CookieOptions
  {
    /// Path scope of the cookie. Defaults to "/".
    std::string path{"/"};

    /// Optional domain scope of the cookie.
    std::optional<std::string> domain;

    /**
     * @brief Optional absolute expiration date.
     *
     * @details
     * The date is represented as an IMF-fixdate string,
     * such as "Wed, 21 Oct 2015 07:28:00 GMT".
     */
    std::optional<std::string> expires;

    /// Optional lifetime of the cookie, in seconds.
    std::optional<std::int64_t> max_age;

    /// Restricts access from client-side JavaScript.
    bool http_only{true};

    /// Requests transmission over secure connections.
    bool secure{false};

    /// Cross-site cookie policy. Defaults to Lax.
    SameSite same_site{SameSite::Lax};
  };
}

#endif // RIX_COOKIES_HPP
