#pragma once

#include <rix/Json.hpp>
#include <rix/Cookies.hpp>
#include <rix/Sse.hpp>
#include <vix/http/Http.hpp>
#include <string>
#include <string_view>
#include <optional>
#include <functional>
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
    [[nodiscard]] unsigned status_code() const noexcept { return value_.status_code; }
    Response &created() { return status(201); }
    Response &no_content() { return status(204); }
    Response &not_modified() { return status(304); }
    Response &header(std::string name, std::string value);
    [[nodiscard]] std::string_view header_value(std::string_view name) const noexcept;
    Response &text(std::string_view value);
    Response &json(const Json &value);
    Response &file(std::string path,
                   std::string content_type = "application/octet-stream");
    Response &sse(SseProducer producer, SseOptions options = {});
    Response &cookie(std::string name, std::string value, CookieOptions options = {});
    Response &delete_cookie(std::string name, CookieOptions options = {});
    // Called once only after the complete response has been sent successfully.
    // The callback must be short and must not throw; failures are isolated from
    // the already completed client exchange.
    Response &on_complete(std::function<void()> callback)
    { completion_ = std::move(callback); return *this; }
    template <class Key, class Value, class... Rest>
    Response &json(Key &&key, Value &&value, Rest &&...rest)
    { return json(rix::json(std::forward<Key>(key), std::forward<Value>(value),
                            std::forward<Rest>(rest)...)); }
    [[nodiscard]] vix::http::Response take() && { return std::move(value_); }
    [[nodiscard]] const FileBody *file_body() const noexcept
    { return file_ ? &*file_ : nullptr; }
    [[nodiscard]] std::optional<SseBody> take_sse() && { return std::move(sse_); }
    [[nodiscard]] std::function<void()> take_completion() &&
    { return std::move(completion_); }

  private:
    vix::http::Response value_{};
    std::optional<FileBody> file_{};
    std::optional<SseBody> sse_{};
    std::function<void()> completion_{};
  };
}
