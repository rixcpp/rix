/**
 * @file Cors.cpp
 * @brief Cross-Origin Resource Sharing (CORS) middleware implementation for Rix.
 *
 * @details
 * Implements the CORS middleware used to control cross-origin
 * HTTP access to resources exposed by Rix applications.
 *
 * This file provides:
 * - Case-insensitive HTTP header comparisons.
 * - CORS origin, method, and header validation.
 * - CORS policy configuration and verification.
 * - Preflight request detection and processing.
 * - Allowed-origin and allowed-method verification.
 * - Credentialed cross-origin response configuration.
 * - Access-Control response header generation.
 * - Vary header management for HTTP caching.
 *
 * @par Policy validation
 * The middleware validates its configuration before
 * accepting requests.
 *
 * Origins and HTTP methods must be configured.
 * Wildcard origins cannot be combined with credentials.
 *
 * @par Preflight processing
 * CORS preflight requests are identified through the
 * OPTIONS method and Access-Control-Request-Method header.
 *
 * The middleware validates the requested origin, method,
 * and headers against the configured policy and the
 * methods available for the matched application route.
 *
 * Requests that fail preflight validation receive
 * an HTTP 403 response.
 *
 * @par Request processing
 * Requests without an Origin header continue through
 * the middleware chain without CORS processing.
 *
 * Other requests are delegated to the next middleware
 * or route handler, with appropriate CORS response
 * headers applied according to the configured policy.
 *
 * @par Concurrency
 * The validated policy is stored through shared ownership
 * as an immutable CorsPolicy.
 *
 * The middleware can therefore inspect its configuration
 * without modifying shared policy state.
 *
 * @par Security
 * CORS is a browser-enforced access-control mechanism.
 *
 * It does not replace authentication, authorization,
 * or server-side request validation.
 *
 * @see CorsPolicy
 * @see Middleware
 * @see Request
 * @see Response
 */

#include <rix/Cors.hpp>

#include <algorithm>
#include <cctype>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace rix
{
  namespace
  {
    bool equal_ci(std::string_view a, std::string_view b)
    {
      if (a.size() != b.size())
        return false;

      for (std::size_t i = 0; i < a.size(); ++i)
      {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
          return false;
      }

      return true;
    }

    std::string_view trim(std::string_view text)
    {
      while (!text.empty() &&
             (text.front() == ' ' || text.front() == '\t'))
      {
        text.remove_prefix(1);
      }

      while (!text.empty() &&
             (text.back() == ' ' || text.back() == '\t'))
      {
        text.remove_suffix(1);
      }

      return text;
    }

    bool token(std::string_view text)
    {
      if (text.empty())
        return false;

      constexpr std::string_view punctuation =
          "!#$%&'*+-.^_`|~";

      for (const unsigned char ch : text)
      {
        if (!std::isalnum(ch) &&
            punctuation.find(ch) == punctuation.npos)
          return false;
      }

      return true;
    }

    bool valid_origin(std::string_view origin)
    {
      if (origin == "*")
        return true;

      if (origin.starts_with("https://"))
      {
        origin.remove_prefix(8);
      }
      else if (origin.starts_with("http://"))
      {
        origin.remove_prefix(7);
      }
      else
      {
        return false;
      }

      if (origin.empty())
        return false;

      for (const unsigned char ch : origin)
      {
        if (!std::isalnum(ch) &&
            ch != '.' &&
            ch != '-' &&
            ch != ':' &&
            ch != '[' &&
            ch != ']')
          return false;
      }

      return true;
    }

    bool has(
        const std::vector<std::string> &values,
        std::string_view value,
        bool case_insensitive = false)
    {
      return std::any_of(
          values.begin(),
          values.end(),
          [&](const auto &item)
          {
            return case_insensitive
                       ? equal_ci(item, value)
                       : item == value;
          });
    }

    bool list_has(
        std::string_view values,
        std::string_view sought,
        bool case_insensitive = false)
    {
      while (!values.empty())
      {
        const auto comma = values.find(',');
        const auto item = trim(values.substr(0, comma));

        if (case_insensitive
                ? equal_ci(item, sought)
                : item == sought)
          return true;

        if (comma == values.npos)
          break;

        values.remove_prefix(comma + 1);
      }

      return false;
    }

    void vary(Response &response, std::string_view name)
    {
      std::string existing(response.header_value("Vary"));

      if (existing == "*" || list_has(existing, name, true))
        return;

      if (!existing.empty())
        existing += ", ";

      existing += name;

      response.header("Vary", std::move(existing));
    }

    std::string join(const std::vector<std::string> &items)
    {
      std::string result;

      for (const auto &item : items)
      {
        if (!result.empty())
          result += ", ";

        result += item;
      }

      return result;
    }

    bool requested_headers_allowed(
        std::string_view requested,
        const std::vector<std::string> &allowed,
        std::string &normalized)
    {
      if (requested.empty())
        return true;

      while (!requested.empty())
      {
        const auto comma = requested.find(',');
        const auto name = trim(
            requested.substr(0, comma));

        if (!token(name) || !has(allowed, name, true))
          return false;

        if (!normalized.empty())
          normalized += ", ";

        normalized += name;

        if (comma == requested.npos)
          break;

        requested.remove_prefix(comma + 1);

        if (requested.empty())
          return false;
      }

      return true;
    }
  }

  Middleware cors(CorsPolicy policy)
  {
    if (policy.origins.empty() || policy.methods.empty())
      throw std::invalid_argument(
          "CORS origins and methods must be configured");

    for (const auto &origin : policy.origins)
    {
      if (!valid_origin(origin))
        throw std::invalid_argument("invalid CORS origin");
    }

    if (policy.credentials && has(policy.origins, "*"))
      throw std::invalid_argument(
          "credentialed CORS cannot use wildcard origins");

    for (const auto &method : policy.methods)
    {
      if (!token(method))
        throw std::invalid_argument("invalid CORS method");
    }

    for (const auto &header : policy.headers)
    {
      if (!token(header))
        throw std::invalid_argument(
            "invalid CORS request header");
    }

    for (const auto &header : policy.exposed_headers)
    {
      if (!token(header))
        throw std::invalid_argument(
            "invalid CORS exposed header");
    }

    auto configured = std::make_shared<const CorsPolicy>(
        std::move(policy));

    return [configured](
               Request &request,
               Next &next) -> Response
    {
      const auto origin = request.header("Origin");

      if (origin.empty())
        return next();

      const auto requested_method =
          request.header("Access-Control-Request-Method");

      const bool preflight =
          request.method() == "OPTIONS" &&
          !requested_method.empty();

      const bool wildcard =
          has(configured->origins, "*");

      const bool allowed_origin =
          wildcard || has(configured->origins, origin);

      if (preflight)
      {
        std::string requested_headers;

        const bool allowed =
            allowed_origin &&
            token(requested_method) &&
            has(configured->methods, requested_method) &&
            list_has(
                request.allowed_methods(),
                requested_method) &&
            requested_headers_allowed(
                request.header("Access-Control-Request-Headers"),
                configured->headers,
                requested_headers);

        if (!allowed)
        {
          Response denied;

          denied.status(403).text("CORS preflight denied");

          vary(denied, "Origin");
          vary(denied, "Access-Control-Request-Method");
          vary(denied, "Access-Control-Request-Headers");

          return denied;
        }

        auto response = next();

        response.header(
            "Access-Control-Allow-Origin",
            wildcard ? "*" : std::string(origin));

        response.header(
            "Access-Control-Allow-Methods",
            join(configured->methods));

        if (!requested_headers.empty())
        {
          response.header(
              "Access-Control-Allow-Headers",
              std::move(requested_headers));
        }

        if (configured->credentials)
        {
          response.header(
              "Access-Control-Allow-Credentials",
              "true");
        }

        if (configured->max_age_seconds)
        {
          response.header(
              "Access-Control-Max-Age",
              std::to_string(*configured->max_age_seconds));
        }

        if (!wildcard)
          vary(response, "Origin");

        vary(response, "Access-Control-Request-Method");
        vary(response, "Access-Control-Request-Headers");

        return response;
      }

      auto response = next();

      if (allowed_origin)
      {
        response.header(
            "Access-Control-Allow-Origin",
            wildcard ? "*" : std::string(origin));

        if (configured->credentials)
        {
          response.header(
              "Access-Control-Allow-Credentials",
              "true");
        }

        if (!configured->exposed_headers.empty())
        {
          response.header(
              "Access-Control-Expose-Headers",
              join(configured->exposed_headers));
        }
      }

      if (!wildcard)
        vary(response, "Origin");

      return response;
    };
  }

} // namespace rix
