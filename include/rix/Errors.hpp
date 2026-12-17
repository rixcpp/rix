#pragma once

#include <rix/Request.hpp>
#include <rix/Response.hpp>

#include <exception>
#include <functional>
#include <string>

namespace rix
{
  enum class ErrorKind { NotFound, MethodNotAllowed, Validation, Internal };

  // The exception is for application diagnostics only. Default client
  // responses never include it. The Request is borrowed during the callback.
  struct ErrorContext
  {
    ErrorKind kind{ErrorKind::Internal};
    std::string allowed_methods;
    std::string field;
    std::string message;
    std::exception_ptr exception;
  };

  using ErrorHandler = std::function<Response(const Request &, const ErrorContext &)>;

  class ValidationFailure final : public std::exception
  {
  public:
    ValidationFailure(std::string field, std::string message)
        : field_(std::move(field)), message_(std::move(message)) {}
    [[nodiscard]] const std::string &field() const noexcept { return field_; }
    [[nodiscard]] const std::string &message() const noexcept { return message_; }
    const char *what() const noexcept override { return "request validation failed"; }

  private:
    std::string field_;
    std::string message_;
  };
}
