/**
 * @file App.cpp
 * @brief HTTP application routing, request dispatch, and lifecycle management for Rix.
 *
 * @details
 * Implements the core HTTP application behavior of the Rix
 * framework, including route registration, request dispatch,
 * middleware execution, response construction, and server
 * lifecycle management.
 *
 * This file provides the implementation of:
 * - HTTP request accessors and parameter extraction.
 * - HTTP response status, headers, and body configuration.
 * - Application-wide middleware registration.
 * - Custom error handler registration and error responses.
 * - Route registration and path validation.
 * - Route groups and middleware composition.
 * - Route matching and HTTP method resolution.
 * - Request dispatch through middleware and handlers.
 * - HTTP server initialization and execution.
 * - Application shutdown and endpoint inspection.
 *
 * @par Routing
 * Routes are associated with HTTP methods and path patterns.
 *
 * Route registration validates path structure and rejects
 * ambiguous patterns for the same HTTP method.
 *
 * Route selection considers static path segments, dynamic
 * parameters, and HTTP method compatibility.
 *
 * The implementation also provides HEAD fallback behavior,
 * automatic OPTIONS handling, and allowed-method discovery.
 *
 * @par Middleware
 * Request processing follows a middleware chain composed
 * of application-wide and route-specific middleware.
 *
 * Each middleware receives a Request and a single-use Next
 * continuation, allowing it to delegate processing or
 * return a response directly.
 *
 * @par Error handling
 * Request-processing failures are classified using ErrorKind
 * and represented through ErrorContext.
 *
 * Applications may register custom error handlers.
 * Default responses are provided for unmatched routes,
 * unsupported HTTP methods, validation failures, and
 * internal errors.
 *
 * Internal exceptions are not exposed by default HTTP
 * error responses.
 *
 * @par Concurrency
 * Application configuration and lifecycle operations use
 * mutex-protected state.
 *
 * Request processing is delegated to the bounded concurrent
 * HTTP server infrastructure provided by Rix and Vix.
 *
 * Application handlers and middleware remain responsible
 * for synchronizing their own shared mutable state.
 *
 * @par Resource management
 * The application manages the active server through shared
 * ownership and stores operations for requesting shutdown
 * and querying the listening endpoint.
 *
 * HTTP execution uses configured connection, handler,
 * message, and streaming resource limits.
 *
 * @par Security
 * Incoming request data is untrusted and must be validated
 * before use in security-sensitive application operations.
 *
 * Routing and middleware do not automatically provide
 * authentication or authorization.
 *
 * @see App
 * @see App::Group
 * @see Request
 * @see Response
 * @see Middleware
 * @see Next
 * @see ErrorContext
 * @see HttpConcurrentServer
 */

#include <rix/Router.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <iterator>

namespace rix
{
  namespace
  {
    bool equal_ci(std::string_view a, std::string_view b)
    {
      if (a.size() != b.size())
        return false;

      for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
          return false;

      return true;
    }

    std::vector<std::string_view> segments(std::string_view path)
    {
      std::vector<std::string_view> result;

      if (path == "/")
        return result;

      path.remove_prefix(1);

      while (!path.empty())
      {
        const auto slash = path.find('/');
        result.push_back(path.substr(0, slash));

        if (slash == path.npos)
          break;

        path.remove_prefix(slash + 1);
      }

      return result;
    }

    bool parameter(std::string_view value)
    {
      return value.size() >= 3 && value.front() == '{' && value.back() == '}';
    }

    void validate_route_path(std::string_view path)
    {
      if (path.empty() || path.front() != '/' || path.find('?') != path.npos ||
          path.find('#') != path.npos || (path.size() > 1 && path.back() == '/'))
        throw std::invalid_argument("route must be a canonical absolute path");

      for (const auto part : segments(path))
      {
        if (part.empty())
          throw std::invalid_argument("empty route segment");

        if (part.find('{') == part.npos && part.find('}') == part.npos)
          continue;

        if (!parameter(part))
          throw std::invalid_argument("invalid route parameter");

        const auto name = part.substr(1, part.size() - 2);

        if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name.front())) ||
                              name.front() == '_'))
          throw std::invalid_argument("invalid route parameter name");

        for (const char ch : name)
          if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_'))
            throw std::invalid_argument("invalid route parameter name");
      }
    }

    std::string join_path(std::string_view prefix, std::string_view path)
    {
      validate_route_path(path);

      if (prefix == "/")
        return std::string(path);

      if (path == "/")
        return std::string(prefix);

      return std::string(prefix) + std::string(path);
    }

    Response default_error(const ErrorContext &context)
    {
      Response response;

      switch (context.kind)
      {
      case ErrorKind::NotFound:
        return response.status(404).text("Not Found");

      case ErrorKind::MethodNotAllowed:
        return response.status(405)
            .header("Allow", context.allowed_methods)
            .text("Method Not Allowed");

      case ErrorKind::Validation:
        return response.status(400).json(
            "error", "validation_failed",
            "field", context.field,
            "message", context.message);

      case ErrorKind::Internal:
        return response.status(500).text("Internal Server Error");
      }

      return response.status(500).text("Internal Server Error");
    }

    std::string_view reason(unsigned code)
    {
      switch (code)
      {
      case 200:
        return "OK";
      case 201:
        return "Created";
      case 202:
        return "Accepted";
      case 302:
        return "Found";
      case 204:
        return "No Content";
      case 400:
        return "Bad Request";
      case 401:
        return "Unauthorized";
      case 403:
        return "Forbidden";
      case 404:
        return "Not Found";
      case 405:
        return "Method Not Allowed";
      case 409:
        return "Conflict";
      case 422:
        return "Unprocessable Content";
      case 429:
        return "Too Many Requests";
      case 500:
        return "Internal Server Error";
      case 503:
        return "Service Unavailable";
      default:
        return "";
      }
    }
  }

  std::string_view Request::path() const noexcept
  {
    return std::string_view(value_.target).substr(0, value_.target.find('?'));
  }

  std::string_view Request::query(std::string_view name) const noexcept
  {
    return query_value(name).value_or(std::string_view{});
  }

  std::optional<std::string_view> Request::query_value(std::string_view name) const noexcept
  {
    auto target = std::string_view(value_.target);
    const auto question = target.find('?');

    if (question == target.npos)
      return std::nullopt;

    target.remove_prefix(question + 1);

    while (!target.empty())
    {
      const auto ampersand = target.find('&');
      const auto pair = target.substr(0, ampersand);
      const auto equals = pair.find('=');

      if (pair.substr(0, equals) == name)
        return equals == pair.npos ? std::string_view{} : pair.substr(equals + 1);

      if (ampersand == target.npos)
        break;

      target.remove_prefix(ampersand + 1);
    }

    return std::nullopt;
  }

  std::string_view Request::param(std::string_view name) const noexcept
  {
    return param_value(name).value_or(std::string_view{});
  }

  std::optional<std::string_view> Request::param_value(std::string_view name) const noexcept
  {
    for (const auto &[key, value] : params_)
      if (key == name)
        return value;

    return std::nullopt;
  }

  std::string_view Request::header(std::string_view name) const noexcept
  {
    for (const auto &field : value_.headers)
      if (equal_ci(field.name, name))
        return field.value;

    return {};
  }

  std::optional<Json> Request::json_body() const
  {
    auto parsed = Json::parse(body(), nullptr, false);

    if (parsed.is_discarded())
      return std::nullopt;

    return parsed;
  }

  Response &Response::status(unsigned code)
  {
    if (code < 200 || code > 599)
      throw std::invalid_argument("invalid HTTP response status");

    value_.status_code = code;
    value_.reason = reason(code);

    if (code == 204 || code == 205 || code == 304)
    {
      value_.body.clear();
      file_.reset();
      sse_.reset();
    }

    return *this;
  }

  Response &Response::header(std::string name, std::string value)
  {
    for (auto &field : value_.headers)
      if (equal_ci(field.name, name))
      {
        field.name = std::move(name);
        field.value = std::move(value);
        return *this;
      }

    value_.headers.push_back({std::move(name), std::move(value)});
    return *this;
  }

  std::string_view Response::header_value(std::string_view name) const noexcept
  {
    for (const auto &field : value_.headers)
      if (equal_ci(field.name, name))
        return field.value;

    return {};
  }

  Response &Response::text(std::string_view value)
  {
    if (value_.status_code == 204 || value_.status_code == 205 || value_.status_code == 304)
      throw std::logic_error("response status cannot have a body");

    header("Content-Type", "text/plain; charset=utf-8");
    file_.reset();
    sse_.reset();
    value_.body.resize(value.size());

    if (!value.empty())
      std::memcpy(value_.body.data(), value.data(), value.size());

    return *this;
  }

  Response &Response::json(const Json &value)
  {
    if (value_.status_code == 204 || value_.status_code == 205 || value_.status_code == 304)
      throw std::logic_error("response status cannot have a body");

    const auto encoded = value.dump();

    header("Content-Type", "application/json");
    file_.reset();
    sse_.reset();
    value_.body.resize(encoded.size());

    if (!encoded.empty())
      std::memcpy(value_.body.data(), encoded.data(), encoded.size());

    return *this;
  }

  Response &Response::file(std::string path, std::string content_type)
  {
    if (value_.status_code == 204 || value_.status_code == 205 || value_.status_code == 304)
      throw std::logic_error("response status cannot have a body");

    if (path.empty())
      throw std::invalid_argument("file path is empty");

    header("Content-Type", content_type);
    value_.body.clear();
    file_ = FileBody{std::move(path), std::move(content_type)};
    sse_.reset();

    return *this;
  }

  App &App::use(Middleware middleware)
  {
    if (!middleware)
      throw std::invalid_argument("middleware is empty");

    std::lock_guard lock(mutex_);

    if (running_)
      throw std::logic_error("middleware cannot change while App is running");

    middleware_.push_back(std::move(middleware));
    return *this;
  }

  App &App::on_error(ErrorKind kind, ErrorHandler handler)
  {
    if (!handler)
      throw std::invalid_argument("error handler is empty");

    const auto index = static_cast<std::size_t>(kind);

    if (index >= error_handlers_.size())
      throw std::invalid_argument("invalid error kind");

    std::lock_guard lock(mutex_);

    if (running_)
      throw std::logic_error("error handlers cannot change while App is running");

    error_handlers_[index] = std::move(handler);
    return *this;
  }

  Response App::render_error(
      const vix::http::Request &request,
      const std::vector<std::pair<std::string, std::string>> &params,
      const ErrorContext &context) const
  {
    const auto index = static_cast<std::size_t>(context.kind);

    if (index < error_handlers_.size() && error_handlers_[index])
    {
      try
      {
        Request web_request{request, params};
        auto response = error_handlers_[index](web_request, context);

        if (context.kind == ErrorKind::MethodNotAllowed && response.status_code() == 405)
          response.header("Allow", context.allowed_methods);

        return response;
      }
      catch (...)
      {
        return default_error({ErrorKind::Internal});
      }
    }

    return default_error(context);
  }

  App::Group App::group(std::string prefix)
  {
    validate_route_path(prefix);
    return Group{*this, std::move(prefix), {}};
  }

  App::Group &App::Group::use(Middleware middleware)
  {
    if (!middleware)
      throw std::invalid_argument("middleware is empty");

    middleware_.push_back(std::move(middleware));
    return *this;
  }

  App::Group App::Group::group(std::string prefix) const
  {
    return Group{*app_, join_path(prefix_, prefix), middleware_};
  }

  App::Group &App::Group::add(
      std::string method,
      std::string path,
      WebHandler handler,
      std::vector<Middleware> middleware,
      bool streaming)
  {
    std::vector<Middleware> combined = middleware_;
    combined.insert(
        combined.end(),
        std::make_move_iterator(middleware.begin()),
        std::make_move_iterator(middleware.end()));

    app_->add(
        std::move(method),
        join_path(prefix_, path),
        std::move(handler),
        std::move(combined),
        streaming);

    return *this;
  }

  App &App::add(
      std::string method,
      std::string path,
      WebHandler handler,
      std::vector<Middleware> middleware,
      bool streaming)
  {
    if (!handler)
      throw std::invalid_argument("route handler is empty");

    for (const auto &item : middleware)
      if (!item)
        throw std::invalid_argument("route middleware is empty");

    validate_route_path(path);
    const auto parts = segments(path);
    std::lock_guard lock(mutex_);

    if (running_)
      throw std::logic_error("routes cannot change while App is running");

    for (const auto &route : routes_)
    {
      if (route.method != method)
        continue;

      const auto existing = segments(route.pattern);

      if (existing.size() != parts.size())
        continue;

      bool ambiguous = true;

      for (std::size_t i = 0; i < parts.size(); ++i)
        if (parameter(parts[i]) != parameter(existing[i]) ||
            (!parameter(parts[i]) && parts[i] != existing[i]))
        {
          ambiguous = false;
          break;
        }

      if (ambiguous)
        throw std::invalid_argument("ambiguous route pattern");
    }

    routes_.push_back({std::move(method),
                       std::move(path),
                       std::move(handler),
                       std::move(middleware),
                       streaming});

    return *this;
  }

  App::Selection App::select(std::string_view method, std::string_view path) const
  {
    Selection result;

    if (path.empty() || path.front() != '/')
      return result;

    const auto actual = segments(path);
    std::size_t selected_specificity = 0;
    std::size_t path_specificity = 0;
    const Route *head_fallback = nullptr;
    std::vector<std::pair<std::string, std::string>> fallback_params;
    std::size_t fallback_specificity = 0;

    for (const auto &route : routes_)
    {
      const auto expected = segments(route.pattern);

      if (expected.size() != actual.size())
        continue;

      std::vector<std::pair<std::string, std::string>> params;
      bool match = true;
      std::size_t specificity = 0;

      for (std::size_t i = 0; i < actual.size(); ++i)
      {
        if (parameter(expected[i]))
        {
          if (actual[i].empty())
          {
            match = false;
            break;
          }

          params.emplace_back(expected[i].substr(1, expected[i].size() - 2), actual[i]);
        }
        else if (expected[i] != actual[i])
        {
          match = false;
          break;
        }
        else
          ++specificity;
      }

      if (!match)
        continue;

      if (!result.path_route || specificity > path_specificity)
      {
        result.path_route = &route;
        result.path_params = params;
        path_specificity = specificity;
      }

      if (std::find(result.allowed_methods.begin(), result.allowed_methods.end(),
                    route.method) == result.allowed_methods.end())
        result.allowed_methods.push_back(route.method);

      if (route.method != method)
      {
        if (method == "HEAD" && route.method == "GET" &&
            (!head_fallback || specificity > fallback_specificity))
        {
          head_fallback = &route;
          fallback_params = std::move(params);
          fallback_specificity = specificity;
        }

        continue;
      }

      if (!result.route || specificity > selected_specificity)
      {
        result.route = &route;
        result.params = std::move(params);
        selected_specificity = specificity;
      }
    }

    if (!result.route && head_fallback)
    {
      result.route = head_fallback;
      result.params = std::move(fallback_params);
    }

    if (!result.allowed_methods.empty())
    {
      const auto has = [&](std::string_view value)
      {
        return std::find(result.allowed_methods.begin(), result.allowed_methods.end(),
                         value) != result.allowed_methods.end();
      };

      if (has("GET") && !has("HEAD"))
        result.allowed_methods.emplace_back("HEAD");

      if (!has("OPTIONS"))
        result.allowed_methods.emplace_back("OPTIONS");
    }

    return result;
  }

  Response App::dispatch(const vix::http::Request &request, StreamExchange *stream) const
  {
    const auto path = std::string_view(request.target).substr(0, request.target.find('?'));

    if (path.empty() || path.front() != '/')
    {
      Response bad;
      bad.status(400).text("Bad Request");
      return bad;
    }

    auto selected = select(request.method, path);

    if (selected.allowed_methods.empty())
      return render_error(request, {}, {ErrorKind::NotFound});

    std::string allowed;

    for (const auto method_name : {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"})
      if (std::find(selected.allowed_methods.begin(), selected.allowed_methods.end(),
                    method_name) != selected.allowed_methods.end())
      {
        if (!allowed.empty())
          allowed += ", ";

        allowed += method_name;
      }

    const Route *middleware_route = selected.route;
    auto params = selected.params;

    if (!middleware_route && request.method == "OPTIONS")
    {
      for (const auto &header : request.headers)
      {
        if (!equal_ci(header.name, "Access-Control-Request-Method"))
          continue;

        auto target = select(header.value, path);

        if (target.route)
        {
          middleware_route = target.route;
          params = std::move(target.params);
        }
        else if (selected.path_route)
        {
          middleware_route = selected.path_route;
          params = selected.path_params;
        }

        break;
      }
    }

    try
    {
      Request web_request{request, params, stream, allowed};
      const auto global_count = middleware_.size();
      const auto route_count = middleware_route ? middleware_route->middleware.size() : 0;

      auto invoke = [&](auto &&self, std::size_t index) -> Response
      {
        if (index == global_count + route_count)
        {
          if (selected.route)
            return selected.route->handler(web_request);

          if (request.method == "OPTIONS")
          {
            Response response;
            return response.no_content().header("Allow", allowed);
          }

          return render_error(request, params, {ErrorKind::MethodNotAllowed, allowed});
        }

        const auto &item = index < global_count
                               ? middleware_[index]
                               : middleware_route->middleware[index - global_count];

        Next next{[&]
                  { return self(self, index + 1); }};
        return item(web_request, next);
      };

      return invoke(invoke, 0);
    }
    catch (const ValidationFailure &failure)
    {
      return render_error(
          request, params,
          {ErrorKind::Validation, {}, failure.field(), failure.message()});
    }
    catch (...)
    {
      return render_error(
          request, params,
          {ErrorKind::Internal, {}, {}, {}, std::current_exception()});
    }
  }

  vix::Result<ServerStats> App::run(std::uint16_t port)
  {
    std::shared_ptr<HttpConcurrentServer> server;

    {
      std::lock_guard lock(mutex_);

      if (running_)
        return vix::Error{server_already_running, "App is already running"};

      auto config = config_;
      config.port = port;
      auto opened = HttpConcurrentServer::start(std::move(config));

      if (!opened)
        return opened.error();

      server = std::make_shared<HttpConcurrentServer>(opened.take());
      stop_server_ = [server](std::uint32_t wait_ms)
      {
        return server->stop(wait_ms);
      };
      endpoint_server_ = [server]
      {
        return server->local_endpoint();
      };
      running_ = true;
    }

    auto result = server->serve_stream(StreamingHandler{
        [this](const vix::http::StreamRequestHead &head, StreamExchange &exchange,
               vix::CancellationToken) -> vix::Result<void>
        {
          return handle_stream(head, exchange);
        }});

    {
      std::lock_guard lock(mutex_);
      running_ = false;
      stop_server_ = {};
      endpoint_server_ = {};
    }

    return result;
  }

  vix::Result<void> App::stop(std::uint32_t wait_ms)
  {
    std::function<vix::Result<void>(std::uint32_t)> stop;

    {
      std::lock_guard lock(mutex_);
      stop = stop_server_;
    }

    if (!stop)
      return vix::Error{server_stopped, "App is not running"};

    return stop(wait_ms);
  }

  vix::Result<vix::network::Endpoint> App::local_endpoint() const
  {
    std::function<vix::Result<vix::network::Endpoint>()> endpoint;

    {
      std::lock_guard lock(mutex_);
      endpoint = endpoint_server_;
    }

    if (!endpoint)
      return vix::Error{server_stopped, "App is not running"};

    return endpoint();
  }
}
