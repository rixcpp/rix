#pragma once

#include <rix/Json.hpp>
#include <vix/http/Http.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rix
{
  class Request
  {
  public:
    Request(const vix::http::Request &value,
            const std::vector<std::pair<std::string, std::string>> &params)
        : value_(value), params_(params) {}
    [[nodiscard]] std::string_view method() const noexcept { return value_.method; }
    [[nodiscard]] std::string_view target() const noexcept { return value_.target; }
    [[nodiscard]] std::string_view path() const noexcept;
    [[nodiscard]] std::string_view query(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view param(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view header(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view body() const noexcept
    { return {reinterpret_cast<const char *>(value_.body.data()), value_.body.size()}; }
    [[nodiscard]] std::optional<Json> json_body() const;

  private:
    const vix::http::Request &value_;
    const std::vector<std::pair<std::string, std::string>> &params_;
  };
}
