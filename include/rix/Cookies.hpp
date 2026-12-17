#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace rix
{
  enum class SameSite { Unspecified, Lax, Strict, None };

  struct CookieOptions
  {
    std::string path{"/"};
    std::optional<std::string> domain;
    // IMF-fixdate, for example "Wed, 21 Oct 2015 07:28:00 GMT".
    std::optional<std::string> expires;
    std::optional<std::int64_t> max_age;
    bool http_only{true};
    bool secure{};
    SameSite same_site{SameSite::Lax};
  };
}
