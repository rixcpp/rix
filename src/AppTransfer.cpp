#include <rix/Router.hpp>

#include <vix/files/Files.hpp>
#include <vix/files/Errors.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace rix
{
  vix::Result<std::uint64_t> Request::save_to(std::string_view destination)
  {
    if (!stream_) return vix::Error{vix::http::invalid_session_state,
                                    "upload requires a streaming route"};
    auto parsed = vix::files::Path::from_utf8(destination);
    if (!parsed) return parsed.error();
    auto path = parsed.take();
    auto opened = vix::files::open(path,
        vix::files::OpenOptions::create_new(vix::files::FileAccess::write));
    if (!opened) return opened.error();
    auto file = opened.take();
    bool complete = false;
    struct Cleanup
    {
      vix::files::File &file;
      const vix::files::Path &path;
      bool &complete;
      ~Cleanup()
      {
        if (complete) return;
        (void)file.close();
        (void)vix::files::remove_file(path);
      }
    } cleanup{file, path, complete};
    std::array<std::byte, 16384> buffer{};
    std::uint64_t total = 0;
    for (;;)
    {
      auto received = read_body(std::span<std::byte>{buffer}.first(
          std::min(buffer.size(), stream_->chunk_limit())));
      if (!received) return received.error();
      auto chunk = received.take();
      std::size_t offset = 0;
      while (offset < chunk.bytes)
      {
        auto written = file.write_some(std::span<const std::byte>{buffer}
                                           .subspan(offset, chunk.bytes - offset));
        if (!written) return written.error();
        if (written.value() == 0)
          return vix::Error{vix::files::errors::write_failed, "upload write made no progress"};
        offset += written.take();
      }
      total += chunk.bytes;
      if (chunk.end) break;
    }
    auto flushed = file.flush();
    if (!flushed) return flushed.error();
    auto closed = file.close();
    if (!closed) return closed.error();
    complete = true;
    return total;
  }

  vix::Result<void> App::handle_stream(
      const vix::http::StreamRequestHead &head, StreamExchange &exchange)
  {
    vix::http::Request request;
    request.method = head.method;
    request.target = head.target;
    request.version = head.version;
    request.headers = head.headers;
    const auto path = std::string_view(head.target).substr(0, head.target.find('?'));
    const auto selected = select(head.method, path);
    const bool streaming = selected.route && selected.route->streaming;
    std::array<std::byte, 16384> buffer{};
    const auto chunk_limit = std::min(buffer.size(), exchange.chunk_limit());
    if (!streaming)
    {
      if (head.content_length && *head.content_length > config_.limits.request_body_bytes)
        return vix::Error{vix::http::message_too_large,
                          "buffered request exceeds configured body limit"};
      while (!exchange.request_complete())
      {
        auto received = exchange.read_body(std::span<std::byte>{buffer}.first(chunk_limit));
        if (!received) return received.error();
        auto chunk = received.take();
        if (chunk.bytes > config_.limits.request_body_bytes - request.body.size())
          return vix::Error{vix::http::message_too_large,
                            "buffered request exceeds configured body limit"};
        request.body.insert(request.body.end(), buffer.begin(), buffer.begin() + chunk.bytes);
      }
    }
    auto response = dispatch(request, streaming ? &exchange : nullptr);
    // A preflight rejection may leave an upload body unread. Drain it within
    // Vix's configured transfer bound before a response is framed.
    while (!exchange.request_complete())
    {
      auto received = exchange.read_body(std::span<std::byte>{buffer}.first(chunk_limit));
      if (!received) return received.error();
    }

    const auto *planned_file = response.file_body();
    std::optional<vix::files::File> file;
    std::uint64_t length = 0;
    if (planned_file)
    {
      auto path_result = vix::files::Path::from_utf8(planned_file->path);
      if (!path_result) return path_result.error();
      auto opened = vix::files::open(path_result.take(),
          vix::files::OpenOptions::existing(vix::files::FileAccess::read));
      if (!opened)
      {
        response = render_error(request, selected.params,
            {opened.error().identity() == vix::files::errors::not_found
                ? ErrorKind::NotFound : ErrorKind::Internal});
        planned_file = nullptr;
      }
      else
      {
        file.emplace(opened.take());
        auto end = file->seek(0, vix::files::SeekOrigin::end);
        if (!end) return end.error();
        length = end.take();
        if (length > config_.max_stream_response_bytes)
          return vix::Error{vix::http::message_too_large,
                            "download exceeds configured transfer limit"};
        auto reset = file->seek(0, vix::files::SeekOrigin::begin);
        if (!reset) return reset.error();
      }
    }
    auto sse = std::move(response).take_sse();
    auto completion = std::move(response).take_completion();
    auto wire = std::move(response).take();
    if (request.method == "HEAD")
    {
      const auto representation_length = planned_file ? length : wire.body.size();
      wire.body.clear();
      auto begun = exchange.begin_response(wire, representation_length);
      if (!begun) return begun.error();
      auto finished = exchange.finish_response();
      if (finished && completion)
        try { completion(); } catch (...) {}
      return finished;
    }
    if (sse)
    {
      auto begun = exchange.begin_response(wire, std::nullopt);
      if (!begun) return begun.error();
      SseWriter writer{exchange, sse->options, config_.max_stream_response_bytes};
      auto produced = sse->producer(writer);
      if (!produced) return produced.error();
      auto finished = exchange.finish_response();
      if (finished && completion)
        try { completion(); } catch (...) {}
      return finished;
    }
    // Ordinary buffered replies already own their body. Vix can frame and
    // transmit a bounded reply as one operation, avoiding a tiny header write
    // followed by a second write stalled behind the peer's delayed ACK.
    if (!planned_file && wire.body.size() <= config_.stream_chunk_bytes)
    {
      auto sent = exchange.try_send_buffered_response(wire);
      if (!sent) return sent.error();
      if (sent.value())
      {
        if (completion)
          try { completion(); } catch (...) {}
        return vix::Result<void>::success();
      }
    }
    auto body = std::move(wire.body);
    wire.body.clear();
    if (!planned_file) length = body.size();
    auto begun = exchange.begin_response(wire, length);
    if (!begun) return begun.error();
    if (file)
    {
      std::uint64_t remaining = length;
      while (remaining)
      {
        const auto size = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, chunk_limit));
        auto read = file->read_some(std::span<std::byte>{buffer}.first(size));
        if (!read) return read.error();
        if (read.value() == 0)
          return vix::Error{vix::files::errors::read_failed,
                            "download file ended before declared length"};
        auto written = exchange.write_body(std::span<const std::byte>{buffer}.first(read.value()));
        if (!written) return written.error();
        remaining -= read.take();
      }
      auto closed = file->close();
      if (!closed) return closed.error();
    }
    else
    {
      for (std::size_t offset = 0; offset < body.size(); offset += chunk_limit)
      {
        auto written = exchange.write_body(std::span<const std::byte>{body}.subspan(
            offset, std::min(chunk_limit, body.size() - offset)));
        if (!written) return written.error();
      }
    }
    auto finished = exchange.finish_response();
    if (finished && completion)
      try { completion(); } catch (...) {}
    return finished;
  }
}
