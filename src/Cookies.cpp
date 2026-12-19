/**
 * @file Cookies.cpp
 * @brief HTTP cookie parsing, validation, serialization, and deletion for Rix.
 *
 * @details
 * Implements the HTTP cookie operations provided by the Rix
 * Request and Response interfaces.
 *
 * This file provides:
 * - Case-insensitive HTTP header name comparison.
 * - Cookie name and value validation.
 * - Cookie domain and expiration-date validation.
 * - Cookie attribute validation.
 * - Extraction of cookies from incoming HTTP requests.
 * - Serialization of Set-Cookie response headers.
 * - Cookie deletion through expiration attributes.
 *
 * @par Request cookies
 * Incoming Cookie headers are parsed to locate a matching
 * cookie name.
 *
 * The parser validates cookie names and values and returns
 * the first syntactically valid matching cookie.
 *
 * Cookie values are returned without decoding.
 *
 * @par Response cookies
 * Response cookies are serialized using the configured
 * CookieOptions attributes, including Path, Domain,
 * Expires, Max-Age, HttpOnly, Secure, and SameSite.
 *
 * Multiple cookies are represented by independent
 * Set-Cookie response header fields.
 *
 * @par Validation
 * Cookie attributes are checked before serialization.
 *
 * Invalid names, values, domains, expiration formats,
 * and unsupported attribute combinations are rejected.
 *
 * @par Security
 * Client-provided cookie values are untrusted input.
 *
 * Cookie validation does not provide authentication,
 * authorization, or session integrity.
 *
 * Applications remain responsible for validating session
 * identifiers and enforcing appropriate security policies.
 *
 * @see Request
 * @see Response
 * @see CookieOptions
 * @see SameSite
 */

#include <rix/Request.hpp>
#include <rix/Response.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>
#include <string_view>
#include <utility>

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

    std::string_view trim(std::string_view value)
    {
      while (!value.empty() &&
             (value.front() == ' ' || value.front() == '\t'))
      {
        value.remove_prefix(1);
      }

      while (!value.empty() &&
             (value.back() == ' ' || value.back() == '\t'))
      {
        value.remove_suffix(1);
      }

      return value;
    }

    bool cookie_name(std::string_view value)
    {
      if (value.empty())
        return false;

      constexpr std::string_view punctuation =
          "!#$%&'*+-.^_`|~";

      for (const unsigned char ch : value)
      {
        if (!std::isalnum(ch) &&
            punctuation.find(ch) == punctuation.npos)
          return false;
      }

      return true;
    }

    bool cookie_value(std::string_view value)
    {
      for (const unsigned char ch : value)
      {
        if (ch != 0x21 &&
            !(ch >= 0x23 && ch <= 0x2b) &&
            !(ch >= 0x2d && ch <= 0x3a) &&
            !(ch >= 0x3c && ch <= 0x5b) &&
            !(ch >= 0x5d && ch <= 0x7e))
          return false;
      }

      return true;
    }

    bool domain_value(std::string_view domain)
    {
      if (domain.empty() ||
          domain.size() > 253 ||
          domain.back() == '.')
        return false;

      while (!domain.empty())
      {
        const auto dot = domain.find('.');
        const auto label = domain.substr(0, dot);

        if (label.empty() ||
            label.size() > 63 ||
            label.front() == '-' ||
            label.back() == '-')
          return false;

        for (const unsigned char ch : label)
        {
          if (!std::isalnum(ch) && ch != '-')
            return false;
        }

        if (dot == domain.npos)
          break;

        domain.remove_prefix(dot + 1);
      }

      return true;
    }

    bool date_value(std::string_view date)
    {
      if (date.size() != 29 ||
          date[3] != ',' ||
          date[4] != ' ' ||
          date[7] != ' ' ||
          date[11] != ' ' ||
          date[16] != ' ' ||
          date[19] != ':' ||
          date[22] != ':' ||
          date[25] != ' ' ||
          date.substr(26) != "GMT")
        return false;

      constexpr std::array<std::string_view, 7> weekdays{
          "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

      constexpr std::array<std::string_view, 12> months{
          "Jan", "Feb", "Mar", "Apr", "May", "Jun",
          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

      if (std::find(
              weekdays.begin(),
              weekdays.end(),
              date.substr(0, 3)) == weekdays.end() ||
          std::find(
              months.begin(),
              months.end(),
              date.substr(8, 3)) == months.end())
        return false;

      for (const auto index :
           {5, 6, 12, 13, 14, 15, 17, 18, 20, 21, 23, 24})
      {
        if (!std::isdigit(static_cast<unsigned char>(date[index])))
          return false;
      }

      const auto number = [&](int index)
      {
        return (date[index] - '0') * 10 +
               date[index + 1] - '0';
      };

      return number(5) >= 1 &&
             number(5) <= 31 &&
             number(17) <= 23 &&
             number(20) <= 59 &&
             number(23) <= 59;
    }

    void validate_options(const CookieOptions &options)
    {
      if (options.path.empty() ||
          options.path.front() != '/')
        throw std::invalid_argument(
            "cookie path must start with /");

      for (const unsigned char ch : options.path)
      {
        if (ch < 0x20 || ch >= 0x7f || ch == ';')
          throw std::invalid_argument("invalid cookie path");
      }

      if (options.domain &&
          !domain_value(*options.domain))
        throw std::invalid_argument("invalid cookie domain");

      if (options.expires &&
          !date_value(*options.expires))
        throw std::invalid_argument(
            "invalid cookie expires date");

      if (options.max_age &&
          *options.max_age < 0)
        throw std::invalid_argument(
            "cookie max age must not be negative");

      if (options.same_site == SameSite::None &&
          !options.secure)
        throw std::invalid_argument(
            "SameSite=None requires Secure");
    }
  }

  std::optional<std::string_view>
  Request::cookie(std::string_view name) const noexcept
  {
    if (!cookie_name(name))
      return std::nullopt;

    for (const auto &field : value_.headers)
    {
      if (!equal_ci(field.name, "Cookie"))
        continue;

      auto remaining = std::string_view(field.value);

      while (!remaining.empty())
      {
        const auto semicolon = remaining.find(';');
        const auto item = trim(
            remaining.substr(0, semicolon));

        const auto equals = item.find('=');

        if (equals != item.npos)
        {
          const auto key = trim(item.substr(0, equals));

          auto value = trim(
              item.substr(equals + 1));

          if (value.size() >= 2 &&
              value.front() == '"' &&
              value.back() == '"')
          {
            value = value.substr(
                1,
                value.size() - 2);
          }

          if (key == name &&
              cookie_name(key) &&
              cookie_value(value))
            return value;
        }

        if (semicolon == remaining.npos)
          break;

        remaining.remove_prefix(semicolon + 1);
      }
    }

    return std::nullopt;
  }

  Response &Response::cookie(
      std::string name,
      std::string value,
      CookieOptions options)
  {
    if (!cookie_name(name))
      throw std::invalid_argument("invalid cookie name");

    if (!cookie_value(value))
      throw std::invalid_argument("invalid cookie value");

    validate_options(options);

    std::string serialized =
        std::move(name) + "=" + std::move(value) +
        "; Path=" + options.path;

    if (options.domain)
      serialized += "; Domain=" + *options.domain;

    if (options.expires)
      serialized += "; Expires=" + *options.expires;

    if (options.max_age)
      serialized += "; Max-Age=" +
                    std::to_string(*options.max_age);

    if (options.http_only)
      serialized += "; HttpOnly";

    if (options.secure)
      serialized += "; Secure";

    switch (options.same_site)
    {
    case SameSite::Unspecified:
      break;

    case SameSite::Lax:
      serialized += "; SameSite=Lax";
      break;

    case SameSite::Strict:
      serialized += "; SameSite=Strict";
      break;

    case SameSite::None:
      serialized += "; SameSite=None";
      break;

    default:
      throw std::invalid_argument(
          "invalid cookie SameSite policy");
    }

    value_.headers.push_back({"Set-Cookie",
                              std::move(serialized)});

    return *this;
  }

  Response &Response::delete_cookie(
      std::string name,
      CookieOptions options)
  {
    options.max_age = 0;
    options.expires = "Thu, 01 Jan 1970 00:00:00 GMT";

    return cookie(
        std::move(name),
        "",
        std::move(options));
  }

} // namespace rix
