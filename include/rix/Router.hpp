#pragma once

#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Server.hpp>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace rix
{
  class App final
  {
  public:
    explicit App(ConcurrentServerConfig config = {}) : config_(std::move(config)) {}
    App(const App &) = delete;
    App &operator=(const App &) = delete;
    template <class F> App &get(std::string path, F &&handler)
    { return add("GET", std::move(path), adapt(std::forward<F>(handler))); }
    template <class F> App &post(std::string path, F &&handler)
    { return add("POST", std::move(path), adapt(std::forward<F>(handler))); }
    template <class F> App &put(std::string path, F &&handler)
    { return add("PUT", std::move(path), adapt(std::forward<F>(handler))); }
    template <class F> App &del(std::string path, F &&handler)
    { return add("DELETE", std::move(path), adapt(std::forward<F>(handler))); }

    [[nodiscard]] vix::Result<ServerStats> run(std::uint16_t port);
    [[nodiscard]] vix::Result<void> stop(std::uint32_t wait_ms = 5000);
    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;

  private:
    using WebHandler = std::function<vix::http::Response(const Request &)>;
    struct Route { std::string method, pattern; WebHandler handler; };
    App &add(std::string method, std::string path, WebHandler handler);
    vix::http::Response dispatch(const vix::http::Request &request) const;

    template <class T> static vix::http::Response convert(T &&value)
    {
      using U = std::remove_cvref_t<T>;
      if constexpr (std::is_same_v<U, Response>) return std::move(value).take();
      else if constexpr (std::is_same_v<U, vix::http::Response>) return std::forward<T>(value);
      else if constexpr (std::is_same_v<U, Json>) return std::move(Response{}.json(value)).take();
      else if constexpr (std::is_convertible_v<T, std::string_view>)
        return std::move(Response{}.text(std::string_view(value))).take();
      else static_assert(!sizeof(U), "unsupported Rix handler return type");
    }

    template <class F> static WebHandler adapt(F &&function)
    {
      return [fn = std::forward<F>(function)](const Request &request) mutable
      {
        Response response;
        if constexpr (std::is_invocable_v<F &, const Request &, Response &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &, const Request &, Response &>>)
          { std::invoke(fn, request, response); return std::move(response).take(); }
          else return convert(std::invoke(fn, request, response));
        }
        else if constexpr (std::is_invocable_v<F &, const Request &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &, const Request &>>)
          { std::invoke(fn, request); return std::move(response).take(); }
          else return convert(std::invoke(fn, request));
        }
        else if constexpr (std::is_invocable_v<F &>)
        {
          if constexpr (std::is_void_v<std::invoke_result_t<F &>>)
          { std::invoke(fn); return std::move(response).take(); }
          else return convert(std::invoke(fn));
        }
        else static_assert(!sizeof(F), "handler must accept (), (Request), or (Request, Response)");
      };
    }

    ConcurrentServerConfig config_;
    std::vector<Route> routes_;
    mutable std::mutex mutex_;
    std::shared_ptr<HttpConcurrentServer> server_;
    bool running_{};
  };
}
