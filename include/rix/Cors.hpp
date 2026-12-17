#pragma once

#include <rix/Router.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rix
{
  struct CorsPolicy
  {
    std::vector<std::string> origins;
    std::vector<std::string> methods;
    std::vector<std::string> headers;
    std::vector<std::string> exposed_headers;
    bool credentials{};
    std::optional<std::uint32_t> max_age_seconds;
  };

  // Throws std::invalid_argument for an invalid policy. Exact origins are the
  // default; "*" is permitted only without credentials.
  [[nodiscard]] Middleware cors(CorsPolicy policy);
}
