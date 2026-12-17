#pragma once

#include <rix/Json.hpp>
#include <rix/Stream.hpp>
#include <rix/Multipart.hpp>
#include <vix/http/Http.hpp>
#include <optional>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <unordered_map>

namespace rix
{
  class Request
  {
  public:
    Request(const vix::http::Request &value,
            const std::vector<std::pair<std::string, std::string>> &params,
            StreamExchange *stream = nullptr,
            std::string_view allowed_methods = {})
        : value_(value), params_(params), stream_(stream),
          allowed_methods_(allowed_methods) {}
    [[nodiscard]] std::string_view method() const noexcept { return value_.method; }
    // Methods available for the matched path during App dispatch.
    [[nodiscard]] std::string_view allowed_methods() const noexcept { return allowed_methods_; }
    [[nodiscard]] std::string_view target() const noexcept { return value_.target; }
    [[nodiscard]] std::string_view path() const noexcept;
    [[nodiscard]] std::string_view query(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::string_view> query_value(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view param(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::string_view> param_value(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view header(std::string_view name) const noexcept;
    // Returns the first syntactically valid matching cookie, without decoding.
    [[nodiscard]] std::optional<std::string_view> cookie(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view body() const noexcept
    { return {reinterpret_cast<const char *>(value_.body.data()), value_.body.size()}; }
    [[nodiscard]] std::optional<Json> json_body() const;
    [[nodiscard]] bool streaming() const noexcept { return stream_ != nullptr; }
    [[nodiscard]] std::size_t stream_chunk_limit() const noexcept
    { return stream_ ? stream_->chunk_limit() : 0; }
    [[nodiscard]] vix::Result<vix::http::StreamBodyChunk>
    read_body(std::span<std::byte> buffer)
    {
      if (!stream_) return vix::Error{vix::http::invalid_session_state,
                                      "request is not a streaming route"};
      return stream_->read_body(buffer);
    }
    // Creates only a new destination; a failed or incomplete upload removes it.
    [[nodiscard]] vix::Result<std::uint64_t> save_to(std::string_view path);
    [[nodiscard]] vix::Result<MultipartForm> multipart(const MultipartOptions &options = {})
    { return parse_multipart(*this, options); }
    void set(std::string key, Json value) { context_.insert_or_assign(std::move(key), std::move(value)); }
    [[nodiscard]] const Json *context(std::string_view key) const
    {
      auto found = context_.find(std::string(key));
      return found == context_.end() ? nullptr : &found->second;
    }

  private:
    const vix::http::Request &value_;
    const std::vector<std::pair<std::string, std::string>> &params_;
    std::unordered_map<std::string, Json> context_;
    StreamExchange *stream_{};
    std::string_view allowed_methods_{};
  };
}
