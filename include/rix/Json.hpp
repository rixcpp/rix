#pragma once

#include <vix/json/json.hpp>
#include <string>
#include <utility>

namespace rix
{
  using Json = vix::json::Json;

  inline Json json() { return Json::object(); }

  namespace detail
  {
    template <class Key, class Value, class... Rest>
    void append_json(Json &result, Key &&key, Value &&value, Rest &&...rest)
    {
      result[std::string(std::forward<Key>(key))] = std::forward<Value>(value);
      if constexpr (sizeof...(Rest) != 0)
        append_json(result, std::forward<Rest>(rest)...);
    }
  }

  template <class Key, class Value, class... Rest>
  Json json(Key &&key, Value &&value, Rest &&...rest)
  {
    static_assert(sizeof...(Rest) % 2 == 0, "JSON object arguments must be key/value pairs");
    Json result = Json::object();
    detail::append_json(result, std::forward<Key>(key), std::forward<Value>(value),
                        std::forward<Rest>(rest)...);
    return result;
  }
}
