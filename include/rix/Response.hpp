#pragma once

#include <rix/Json.hpp>
#include <vix/http/Http.hpp>
#include <string>
#include <string_view>
#include <optional>
#include <utility>

namespace rix
{
  class Response
  {
  public:
    struct FileBody { std::string path; std::string content_type; };
    Response() = default;
    explicit Response(vix::http::Response value) : value_(std::move(value)) {}
    Response &status(unsigned code);
    Response &created() { return status(201); }
    Response &no_content() { return status(204); }
    Response &not_modified() { return status(304); }
    Response &header(std::string name, std::string value);
    Response &text(std::string_view value);
    Response &json(const Json &value);
    Response &file(std::string path,
                   std::string content_type = "application/octet-stream");
    template <class Key, class Value, class... Rest>
    Response &json(Key &&key, Value &&value, Rest &&...rest)
    { return json(rix::json(std::forward<Key>(key), std::forward<Value>(value),
                            std::forward<Rest>(rest)...)); }
    [[nodiscard]] vix::http::Response take() && { return std::move(value_); }
    [[nodiscard]] const FileBody *file_body() const noexcept
    { return file_ ? &*file_ : nullptr; }

  private:
    vix::http::Response value_{};
    std::optional<FileBody> file_{};
  };
}
