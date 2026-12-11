#pragma once

#include <rix/Json.hpp>
#include <vix/http/Http.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace rix
{
  class Response
  {
  public:
    Response() = default;
    Response &status(unsigned code);
    Response &created() { return status(201); }
    Response &header(std::string name, std::string value);
    Response &text(std::string_view value);
    Response &json(const Json &value);
    template <class Key, class Value, class... Rest>
    Response &json(Key &&key, Value &&value, Rest &&...rest)
    { return json(rix::json(std::forward<Key>(key), std::forward<Value>(value),
                            std::forward<Rest>(rest)...)); }
    [[nodiscard]] vix::http::Response take() && { return std::move(value_); }

  private:
    vix::http::Response value_{};
  };
}
