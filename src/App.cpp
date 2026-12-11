#include <rix/Router.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>

namespace rix
{
  namespace
  {
    bool equal_ci(std::string_view a, std::string_view b)
    {
      if (a.size() != b.size()) return false;
      for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) return false;
      return true;
    }

    std::vector<std::string_view> segments(std::string_view path)
    {
      std::vector<std::string_view> result;
      if (path == "/") return result;
      path.remove_prefix(1);
      while (!path.empty())
      {
        const auto slash = path.find('/');
        result.push_back(path.substr(0, slash));
        if (slash == path.npos) break;
        path.remove_prefix(slash + 1);
      }
      return result;
    }

    bool parameter(std::string_view value)
    { return value.size() >= 3 && value.front() == '{' && value.back() == '}'; }

    std::string_view reason(unsigned code)
    {
      switch (code)
      {
      case 200: return "OK";
      case 201: return "Created";
      case 202: return "Accepted";
      case 204: return "No Content";
      case 400: return "Bad Request";
      case 401: return "Unauthorized";
      case 403: return "Forbidden";
      case 404: return "Not Found";
      case 405: return "Method Not Allowed";
      case 409: return "Conflict";
      case 422: return "Unprocessable Content";
      case 429: return "Too Many Requests";
      case 500: return "Internal Server Error";
      case 503: return "Service Unavailable";
      default: return "";
      }
    }
  }

  std::string_view Request::path() const noexcept
  { return std::string_view(value_.target).substr(0, value_.target.find('?')); }

  std::string_view Request::query(std::string_view name) const noexcept
  {
    auto target = std::string_view(value_.target);
    const auto question = target.find('?');
    if (question == target.npos) return {};
    target.remove_prefix(question + 1);
    while (!target.empty())
    {
      const auto ampersand = target.find('&');
      const auto pair = target.substr(0, ampersand);
      const auto equals = pair.find('=');
      if (pair.substr(0, equals) == name)
        return equals == pair.npos ? std::string_view{} : pair.substr(equals + 1);
      if (ampersand == target.npos) break;
      target.remove_prefix(ampersand + 1);
    }
    return {};
  }

  std::string_view Request::param(std::string_view name) const noexcept
  {
    for (const auto &[key, value] : params_) if (key == name) return value;
    return {};
  }

  std::string_view Request::header(std::string_view name) const noexcept
  {
    for (const auto &field : value_.headers)
      if (equal_ci(field.name, name)) return field.value;
    return {};
  }

  std::optional<Json> Request::json_body() const
  {
    auto parsed = Json::parse(body(), nullptr, false);
    if (parsed.is_discarded()) return std::nullopt;
    return parsed;
  }

  Response &Response::status(unsigned code)
  {
    if (code < 200 || code > 599) throw std::invalid_argument("invalid HTTP response status");
    if (code == 204 || code == 304)
      throw std::invalid_argument("empty no-header responses are unsupported by this Vix SDK");
    value_.status_code = code;
    value_.reason = reason(code);
    if (code == 205) value_.body.clear();
    return *this;
  }

  Response &Response::header(std::string name, std::string value)
  {
    for (auto &field : value_.headers)
      if (equal_ci(field.name, name))
      { field.name = std::move(name); field.value = std::move(value); return *this; }
    value_.headers.push_back({std::move(name), std::move(value)});
    return *this;
  }

  Response &Response::text(std::string_view value)
  {
    if (value_.status_code == 205) throw std::logic_error("205 response cannot have a body");
    header("Content-Type", "text/plain; charset=utf-8");
    value_.body.resize(value.size());
    if (!value.empty()) std::memcpy(value_.body.data(), value.data(), value.size());
    return *this;
  }

  Response &Response::json(const Json &value)
  {
    if (value_.status_code == 205) throw std::logic_error("205 response cannot have a body");
    const auto encoded = value.dump();
    header("Content-Type", "application/json");
    value_.body.resize(encoded.size());
    if (!encoded.empty()) std::memcpy(value_.body.data(), encoded.data(), encoded.size());
    return *this;
  }

  App &App::add(std::string method, std::string path, WebHandler handler)
  {
    if (path.empty() || path.front() != '/' || path.find('?') != path.npos ||
        path.find('#') != path.npos || (path.size() > 1 && path.back() == '/'))
      throw std::invalid_argument("route must be a canonical absolute path");
    const auto parts = segments(path);
    for (const auto part : parts)
    {
      if (part.empty()) throw std::invalid_argument("empty route segment");
      if (part.find('{') != part.npos || part.find('}') != part.npos)
      {
        if (!parameter(part)) throw std::invalid_argument("invalid route parameter");
        const auto name = part.substr(1, part.size() - 2);
        if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name.front())) ||
                              name.front() == '_'))
          throw std::invalid_argument("invalid route parameter name");
        for (const char ch : name)
          if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_'))
            throw std::invalid_argument("invalid route parameter name");
      }
    }
    std::lock_guard lock(mutex_);
    if (running_) throw std::logic_error("routes cannot change while App is running");
    for (const auto &route : routes_)
    {
      if (route.method != method) continue;
      const auto existing = segments(route.pattern);
      if (existing.size() != parts.size()) continue;
      bool ambiguous = true;
      for (std::size_t i = 0; i < parts.size(); ++i)
        if (parameter(parts[i]) != parameter(existing[i]) ||
            (!parameter(parts[i]) && parts[i] != existing[i]))
        { ambiguous = false; break; }
      if (ambiguous) throw std::invalid_argument("ambiguous route pattern");
    }
    routes_.push_back({std::move(method), std::move(path), std::move(handler)});
    return *this;
  }

  vix::http::Response App::dispatch(const vix::http::Request &request) const
  {
    const auto path = std::string_view(request.target).substr(0, request.target.find('?'));
    if (path.empty() || path.front() != '/')
      return std::move(Response{}.status(400).text("Bad Request")).take();
    const auto actual = segments(path);
    bool method_mismatch = false;
    const Route *selected = nullptr;
    std::vector<std::pair<std::string, std::string>> selected_params;
    std::size_t selected_specificity = 0;
    for (const auto &route : routes_)
    {
      const auto expected = segments(route.pattern);
      if (expected.size() != actual.size()) continue;
      std::vector<std::pair<std::string, std::string>> params;
      bool match = true;
      std::size_t specificity = 0;
      for (std::size_t i = 0; i < actual.size(); ++i)
      {
        if (parameter(expected[i]))
        {
          if (actual[i].empty()) { match = false; break; }
          params.emplace_back(expected[i].substr(1, expected[i].size() - 2), actual[i]);
        }
        else if (expected[i] != actual[i]) { match = false; break; }
        else ++specificity;
      }
      if (!match) continue;
      if (route.method != request.method) { method_mismatch = true; continue; }
      if (!selected || specificity > selected_specificity)
      { selected = &route; selected_params = std::move(params); selected_specificity = specificity; }
    }
    if (selected)
    {
      try { return selected->handler(Request{request, selected_params}); }
      catch (...) { return std::move(Response{}.status(500).text("Internal Server Error")).take(); }
    }
    return std::move(Response{}.status(method_mismatch ? 405 : 404)
                     .text(method_mismatch ? "Method Not Allowed" : "Not Found")).take();
  }

  vix::Result<ServerStats> App::run(std::uint16_t port)
  {
    std::shared_ptr<HttpConcurrentServer> server;
    {
      std::lock_guard lock(mutex_);
      if (running_) return vix::Error{server_already_running, "App is already running"};
      auto config = config_;
      config.port = port;
      auto opened = HttpConcurrentServer::start(std::move(config));
      if (!opened) return opened.error();
      server = std::make_shared<HttpConcurrentServer>(opened.take());
      server_ = server;
      running_ = true;
    }
    auto result = server->serve(ConcurrentHandler{[this](const vix::http::Request &req,
                                                          vix::CancellationToken)
      -> vix::Result<vix::http::Response> { return dispatch(req); }});
    {
      std::lock_guard lock(mutex_);
      running_ = false;
      server_.reset();
    }
    return result;
  }

  vix::Result<void> App::stop(std::uint32_t wait_ms)
  {
    std::shared_ptr<HttpConcurrentServer> server;
    { std::lock_guard lock(mutex_); server = server_; }
    if (!server) return vix::Error{server_stopped, "App is not running"};
    return server->stop(wait_ms);
  }

  vix::Result<vix::network::Endpoint> App::local_endpoint() const
  {
    std::shared_ptr<HttpConcurrentServer> server;
    { std::lock_guard lock(mutex_); server = server_; }
    if (!server) return vix::Error{server_stopped, "App is not running"};
    return server->local_endpoint();
  }
}
