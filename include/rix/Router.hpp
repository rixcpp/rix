#pragma once

#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Errors.hpp>
#include <rix/Server.hpp>
#include <vix/tls/TlsConfig.hpp>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <array>

namespace rix
{
  class Next final
  {
  public:
    explicit Next(std::function<Response()> action) : action_(std::move(action)) {}
    Next(const Next &) = delete;
    Next &operator=(const Next &) = delete;
    Next(Next &&) = delete;
    Next &operator=(Next &&) = delete;
    Response operator()()
    {
      if (called_) throw std::logic_error("middleware continuation already used");
      called_ = true;
      return action_();
    }
  private:
    std::function<Response()> action_;
    bool called_{};
  };

  using Middleware = std::function<Response(Request &, Next &)>;

  class App final
  {
    using WebHandler = std::function<Response(Request &)>;
  public:
    // A group is a registration handle. App must outlive it; registered routes
    // copy its prefix and middleware and do not depend on the handle's lifetime.
    class Group final
    {
    public:
      Group(const Group &) = default;
      Group &operator=(const Group &) = default;
      Group(Group &&) noexcept = default;
      Group &operator=(Group &&) noexcept = default;
      Group &use(Middleware middleware);
      [[nodiscard]] Group group(std::string prefix) const;
      template <class F, class... M> Group &get(std::string path, F &&handler, M &&...middleware)
      { return add("GET", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &post(std::string path, F &&handler, M &&...middleware)
      { return add("POST", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &head(std::string path, F &&handler, M &&...middleware)
      { return add("HEAD", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &patch(std::string path, F &&handler, M &&...middleware)
      { return add("PATCH", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &put(std::string path, F &&handler, M &&...middleware)
      { return add("PUT", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &del(std::string path, F &&handler, M &&...middleware)
      { return add("DELETE", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &options(std::string path, F &&handler, M &&...middleware)
      { return add("OPTIONS", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}); }
      template <class F, class... M> Group &stream_post(std::string path, F &&handler, M &&...middleware)
      { return add("POST", std::move(path), App::adapt(std::forward<F>(handler)),
                   {Middleware(std::forward<M>(middleware))...}, true); }

    private:
      friend class App;
      Group(App &app, std::string prefix, std::vector<Middleware> middleware)
          : app_(&app), prefix_(std::move(prefix)), middleware_(std::move(middleware)) {}
      Group &add(std::string method, std::string path, WebHandler handler,
                 std::vector<Middleware> middleware, bool streaming = false);
      App *app_;
      std::string prefix_;
      std::vector<Middleware> middleware_;
    };

    explicit App(ConcurrentServerConfig config = {}) : config_(std::move(config)) {}
    App(const App &) = delete;
    App &operator=(const App &) = delete;
    App &use(Middleware middleware);
    App &on_error(ErrorKind kind, ErrorHandler handler);
    [[nodiscard]] Group group(std::string prefix);
    template <class F, class... M> App &get(std::string path, F &&handler, M &&...middleware)
    { return add("GET", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &post(std::string path, F &&handler, M &&...middleware)
    { return add("POST", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &head(std::string path, F &&handler, M &&...middleware)
    { return add("HEAD", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &patch(std::string path, F &&handler, M &&...middleware)
    { return add("PATCH", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &put(std::string path, F &&handler, M &&...middleware)
    { return add("PUT", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &del(std::string path, F &&handler, M &&...middleware)
    { return add("DELETE", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &options(std::string path, F &&handler, M &&...middleware)
    { return add("OPTIONS", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}); }
    template <class F, class... M> App &stream_post(
        std::string path, F &&handler, M &&...middleware)
    { return add("POST", std::move(path), adapt(std::forward<F>(handler)),
                 {Middleware(std::forward<M>(middleware))...}, true); }

    [[nodiscard]] vix::Result<ServerStats> run(std::uint16_t port);
    [[nodiscard]] vix::Result<ServerStats> run_https(
        std::uint16_t port, vix::tls::TlsServerOptions tls);
    [[nodiscard]] vix::Result<void> stop(std::uint32_t wait_ms = 5000);
    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;

  private:
    struct Route { std::string method, pattern; WebHandler handler;
                   std::vector<Middleware> middleware; bool streaming{}; };
    struct Selection { const Route *route{};
                       std::vector<std::pair<std::string, std::string>> params;
                       const Route *path_route{};
                       std::vector<std::pair<std::string, std::string>> path_params;
                       std::vector<std::string> allowed_methods; };
    App &add(std::string method, std::string path, WebHandler handler,
             std::vector<Middleware> middleware, bool streaming = false);
    Selection select(std::string_view method, std::string_view path) const;
    Response dispatch(const vix::http::Request &request,
                      StreamExchange *stream = nullptr) const;
    Response render_error(const vix::http::Request &request,
                          const std::vector<std::pair<std::string, std::string>> &params,
                          const ErrorContext &context) const;
    vix::Result<void> handle_stream(const vix::http::StreamRequestHead &head,
                                   StreamExchange &exchange);

    template <class T> static Response convert(T &&value)
    {
      using U = std::remove_cvref_t<T>;
      if constexpr (std::is_same_v<U, Response>) return std::forward<T>(value);
      else if constexpr (std::is_same_v<U, vix::http::Response>) return Response{std::forward<T>(value)};
      else if constexpr (std::is_same_v<U, Json>) { Response result; result.json(value); return result; }
      else if constexpr (std::is_convertible_v<T, std::string_view>)
      { Response result; result.text(std::string_view(value)); return result; }
      else static_assert(!sizeof(U), "unsupported Rix handler return type");
    }

    template <class F> static WebHandler adapt(F &&function)
    {
      return [fn = std::forward<F>(function)](Request &request) mutable
      {
        Response response;
        if constexpr (std::is_invocable_v<F &, Request &, Response &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &, Request &, Response &>>)
          { std::invoke(fn, request, response); return response; }
          else return convert(std::invoke(fn, request, response));
        }
        else if constexpr (std::is_invocable_v<F &, Request &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &, Request &>>)
          { std::invoke(fn, request); return response; }
          else return convert(std::invoke(fn, request));
        }
        else if constexpr (std::is_invocable_v<F &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &>>)
          { std::invoke(fn); return response; }
          else return convert(std::invoke(fn));
        }
        else static_assert(!sizeof(F), "handler must accept (), (Request), or (Request, Response)");
      };
    }

    ConcurrentServerConfig config_;
    std::vector<Route> routes_;
    std::vector<Middleware> middleware_;
    std::array<ErrorHandler, 4> error_handlers_{};
    mutable std::mutex mutex_;
    std::function<vix::Result<void>(std::uint32_t)> stop_server_;
    std::function<vix::Result<vix::network::Endpoint>()> endpoint_server_;
    bool running_{};
  };
}
