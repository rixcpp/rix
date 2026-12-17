#include <rix/Response.hpp>
#include <rix/Stream.hpp>
#include <rix/Server.hpp>

#include <algorithm>
#include <stdexcept>

namespace rix
{
  namespace
  {
    bool valid_utf8(std::string_view value)
    {
      for (std::size_t i = 0; i < value.size();)
      {
        auto ch = static_cast<unsigned char>(value[i]);
        if (ch < 0x80) { ++i; continue; }
        int count = ch >= 0xc2 && ch <= 0xdf ? 2 :
                    ch >= 0xe0 && ch <= 0xef ? 3 :
                    ch >= 0xf0 && ch <= 0xf4 ? 4 : 0;
        if (!count || i + count > value.size()) return false;
        for (int j = 1; j < count; ++j)
          if ((static_cast<unsigned char>(value[i + j]) & 0xc0) != 0x80) return false;
        const auto second = static_cast<unsigned char>(value[i + 1]);
        if ((ch == 0xe0 && second < 0xa0) || (ch == 0xed && second >= 0xa0) ||
            (ch == 0xf0 && second < 0x90) || (ch == 0xf4 && second >= 0x90))
          return false;
        i += count;
      }
      return true;
    }

    bool field_value(std::string_view value)
    { return value.find_first_of("\r\n") == value.npos &&
             value.find('\0') == value.npos && valid_utf8(value); }

    std::optional<std::string> format_event(const SseEvent &event, std::size_t maximum)
    {
      std::string result;
      auto append = [&](std::string_view text)
      {
        if (text.size() > maximum - result.size()) return false;
        result.append(text);
        return true;
      };
      if (!event.id.empty() &&
          (!append("id: ") || !append(event.id) || !append("\n"))) return std::nullopt;
      if (!event.event.empty() &&
          (!append("event: ") || !append(event.event) || !append("\n"))) return std::nullopt;
      if (event.retry_ms &&
          (!append("retry: ") || !append(std::to_string(*event.retry_ms)) ||
           !append("\n"))) return std::nullopt;
      std::size_t begin = 0;
      for (std::size_t i = 0; i <= event.data.size(); ++i)
      {
        if (i < event.data.size() && event.data[i] != '\r' && event.data[i] != '\n')
          continue;
        if (!append("data: ") || !append(std::string_view(event.data).substr(begin, i - begin)) ||
            !append("\n")) return std::nullopt;
        if (i < event.data.size() && event.data[i] == '\r' &&
            i + 1 < event.data.size() && event.data[i + 1] == '\n') ++i;
        begin = i + 1;
      }
      if (!append("\n")) return std::nullopt;
      return result;
    }
  }

  Response &Response::sse(SseProducer producer, SseOptions options)
  {
    if (value_.status_code == 204 || value_.status_code == 205 || value_.status_code == 304)
      throw std::logic_error("response status cannot have a body");
    if (!producer || !options.max_event_bytes || !options.max_total_bytes ||
        !options.max_events || options.max_event_bytes > options.max_total_bytes)
      throw std::invalid_argument("invalid SSE producer or limits");
    header("Content-Type", "text/event-stream; charset=utf-8");
    header("Cache-Control", "no-cache");
    value_.body.clear();
    file_.reset();
    sse_ = SseBody{std::move(producer), options};
    return *this;
  }

  bool SseWriter::cancelled() const noexcept { return exchange_->cancelled(); }

  vix::Result<void> SseWriter::write(std::string_view data, bool event)
  {
    if (cancelled()) return vix::Error{operation_cancelled, "SSE exchange was cancelled"};
    if (event && events_ >= options_.max_events)
      return vix::Error{sse_limit_exceeded, "SSE event count exceeded"};
    if (data.size() > options_.max_event_bytes ||
        data.size() > options_.max_total_bytes - bytes_ ||
        data.size() > server_limit_ - bytes_)
      return vix::Error{sse_limit_exceeded, "SSE byte limit exceeded"};
    while (!data.empty())
    {
      const auto size = std::min(data.size(), exchange_->chunk_limit());
      auto written = exchange_->write_body(std::as_bytes(std::span(data.data(), size)));
      if (!written) return written.error();
      bytes_ += size;
      data.remove_prefix(size);
    }
    if (event) ++events_;
    return vix::Result<void>::success();
  }

  vix::Result<void> SseWriter::send(const SseEvent &event)
  {
    if (cancelled()) return vix::Error{operation_cancelled, "SSE exchange was cancelled"};
    if (events_ >= options_.max_events)
      return vix::Error{sse_limit_exceeded, "SSE event count exceeded"};
    if (!field_value(event.id) || !field_value(event.event) ||
        event.data.find('\0') != event.data.npos || !valid_utf8(event.data))
      return vix::Error{invalid_sse_event, "invalid SSE event text"};
    const auto cap = std::min<std::uint64_t>({options_.max_event_bytes,
        options_.max_total_bytes - bytes_, server_limit_ - bytes_});
    auto formatted = format_event(event, static_cast<std::size_t>(cap));
    if (!formatted) return vix::Error{sse_limit_exceeded, "SSE byte limit exceeded"};
    return write(*formatted, true);
  }

  vix::Result<void> SseWriter::comment(std::string_view text)
  {
    if (!field_value(text))
      return vix::Error{invalid_sse_event, "invalid SSE comment text"};
    const auto cap = std::min<std::uint64_t>({options_.max_event_bytes,
        options_.max_total_bytes - bytes_, server_limit_ - bytes_});
    if (cap < 4 || text.size() > cap - 4)
      return vix::Error{sse_limit_exceeded, "SSE byte limit exceeded"};
    return write(": " + std::string(text) + "\n\n", false);
  }
}
