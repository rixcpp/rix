#pragma once

#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Errors.hpp>

#include <cctype>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace rix
{
  class ValidationRules;
  class Validation final
  {
  public:
    explicit Validation(const Request &request) : request_(request) {}

    Validation &body_object()
    {
      if (failed_ || loaded_) return *this;
      loaded_ = true;
      auto parsed = request_.json_body();
      if (!parsed || !parsed->is_object())
      { fail("body", "expected a JSON object"); return *this; }
      body_ = std::move(*parsed);
      return *this;
    }

    Validation &required(std::string_view field)
    {
      body_object();
      if (!failed_ && !body_.contains(std::string(field)))
        fail(field, "field is required");
      return *this;
    }

    Validation &string(std::string_view field, std::size_t minimum = 0,
                       std::size_t maximum = 65536)
    {
      required(field);
      if (failed_) return *this;
      const auto &value = body_.at(std::string(field));
      if (!value.is_string()) fail(field, "expected a string");
      else if (value.get_ref<const std::string &>().size() < minimum ||
               value.get_ref<const std::string &>().size() > maximum)
        fail(field, "string length is outside the allowed range");
      return *this;
    }

    Validation &integer(std::string_view field,
                        std::int64_t minimum = std::numeric_limits<std::int64_t>::min(),
                        std::int64_t maximum = std::numeric_limits<std::int64_t>::max())
    {
      required(field);
      if (failed_) return *this;
      const auto &value = body_.at(std::string(field));
      if (!value.is_number_integer()) fail(field, "expected an integer");
      else if (value.is_number_unsigned())
      {
        const auto number = value.get<std::uint64_t>();
        if (maximum < 0 || number > static_cast<std::uint64_t>(maximum) ||
            (minimum > 0 && number < static_cast<std::uint64_t>(minimum)))
          fail(field, "integer is outside the allowed range");
      }
      else
      {
        const auto number = value.get<std::int64_t>();
        if (number < minimum || number > maximum)
          fail(field, "integer is outside the allowed range");
      }
      return *this;
    }

    Validation &boolean(std::string_view field)
    {
      required(field);
      if (!failed_ && !body_.at(std::string(field)).is_boolean())
        fail(field, "expected a boolean");
      return *this;
    }

    Validation &param(std::string_view name, std::size_t minimum = 1,
                      std::size_t maximum = 128)
    { return check_text("param", name, request_.param(name), minimum, maximum); }

    Validation &query(std::string_view name, std::size_t minimum = 1,
                      std::size_t maximum = 128)
    { return check_text("query", name, request_.query(name), minimum, maximum); }

    [[nodiscard]] const Json &value() const noexcept { return body_; }
    Validation &apply(const ValidationRules &rules);
    // Use inside an App handler to invoke its configured validation error
    // handler. Existing error() callers retain their current behavior.
    void require_valid() const
    { if (failed_) throw ValidationFailure(field_, message_); }
    [[nodiscard]] std::optional<Response> error() const
    {
      if (!failed_) return std::nullopt;
      Response result;
      result.status(400).json("error", "validation_failed", "field", field_,
                              "message", message_);
      return result;
    }

  private:
    void fail(std::string_view field, std::string_view message)
    {
      if (failed_) return;
      failed_ = true;
      field_ = field;
      message_ = message;
    }

    Validation &check_text(std::string_view kind, std::string_view name,
                           std::string_view value, std::size_t minimum,
                           std::size_t maximum)
    {
      if (failed_) return *this;
      if (value.size() < minimum || value.size() > maximum)
      { fail(std::string(kind) + "." + std::string(name), "value length is outside the allowed range"); return *this; }
      for (const unsigned char ch : value)
        if (!(std::isalnum(ch) || ch == '-' || ch == '_'))
        { fail(std::string(kind) + "." + std::string(name), "expected an alphanumeric token"); break; }
      return *this;
    }

    const Request &request_;
    Json body_{};
    bool loaded_{};
    bool failed_{};
    std::string field_;
    std::string message_;
  };
}
