/**
 * @file Validation.cpp
 * @brief Declarative request validation and rule evaluation for Rix.
 *
 * @details
 * Implements the reusable validation rules and their evaluation
 * against incoming HTTP request data.
 *
 * This file provides:
 * - JSON value type matching.
 * - Validation rule registration and configuration checks.
 * - JSON Pointer validation and nested value resolution.
 * - Query and route parameter conversion.
 * - Required field and type validation.
 * - String, array, and object length constraints.
 * - Numeric range validation.
 * - Array element type verification.
 * - Allowed-value membership checks.
 * - Application-defined validation callbacks.
 * - Structured validation failure reporting.
 *
 * @par Rule registration
 * ValidationRules::add() verifies rule configuration before
 * adding the rule to the collection.
 *
 * Invalid names, incompatible types, reversed ranges,
 * unsupported constraints, and malformed JSON Pointers
 * are rejected.
 *
 * @par Rule evaluation
 * Validation::apply() evaluates registered rules in order.
 *
 * The first validation failure is retained, and subsequent
 * rules are not evaluated after a failure.
 *
 * @par Data conversion
 * JSON body values are validated using their existing
 * JSON representations.
 *
 * Query and route parameters are converted from text
 * when numeric or boolean validation is requested.
 *
 * @par Numeric validation
 * Integer and floating-point values are validated using
 * their corresponding numeric representations.
 *
 * Non-finite floating-point values are rejected where
 * the applicable numeric validation requires finite values.
 *
 * @par Custom validation
 * Applications may provide custom validation callbacks
 * that receive a const Json reference.
 *
 * Custom validation failures use the diagnostic message
 * configured by the corresponding rule.
 *
 * @par Error handling
 * Rule configuration errors are reported through
 * std::invalid_argument.
 *
 * Request validation failures are recorded in the
 * Validation instance for subsequent error handling.
 *
 * @par Security
 * All request-derived values are treated as untrusted input.
 *
 * Validation does not replace authentication, authorization,
 * or application-specific business rules.
 *
 * @see Validation
 * @see ValidationRules
 * @see ValidationRule
 * @see ValidationType
 * @see ValidationSource
 */

#include <rix/Validation.hpp>
#include <rix/ValidationRules.hpp>

#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace rix
{
  namespace
  {
    bool matches_type(
        const Json &value,
        ValidationType type)
    {
      switch (type)
      {
      case ValidationType::Any:
        return true;

      case ValidationType::String:
        return value.is_string();

      case ValidationType::Integer:
        return value.is_number_integer();

      case ValidationType::Number:
        return value.is_number();

      case ValidationType::Boolean:
        return value.is_boolean();

      case ValidationType::Object:
        return value.is_object();

      case ValidationType::Array:
        return value.is_array();
      }

      return false;
    }
  }

  ValidationRules &ValidationRules::add(ValidationRule rule)
  {
    if (rule.name.empty())
      throw std::invalid_argument(
          "validation rule name is empty");

    if (rule.source == ValidationSource::Body &&
        rule.name.front() == '/')
    {
      try
      {
        (void)Json::json_pointer(rule.name);
      }
      catch (const Json::exception &)
      {
        throw std::invalid_argument(
            "invalid validation JSON pointer");
      }
    }

    if (rule.source != ValidationSource::Body &&
        (rule.type == ValidationType::Object ||
         rule.type == ValidationType::Array))
    {
      throw std::invalid_argument(
          "query and path values cannot be objects or arrays");
    }

    if (rule.minimum_length &&
        rule.maximum_length &&
        *rule.minimum_length > *rule.maximum_length)
    {
      throw std::invalid_argument(
          "validation length range is reversed");
    }

    if ((rule.minimum_length || rule.maximum_length) &&
        rule.type != ValidationType::String &&
        rule.type != ValidationType::Array &&
        rule.type != ValidationType::Object)
    {
      throw std::invalid_argument(
          "validation length requires a sized type");
    }

    if ((rule.minimum_number &&
         !std::isfinite(*rule.minimum_number)) ||
        (rule.maximum_number &&
         !std::isfinite(*rule.maximum_number)) ||
        (rule.minimum_number &&
         rule.maximum_number &&
         *rule.minimum_number > *rule.maximum_number))
    {
      throw std::invalid_argument(
          "invalid validation numeric range");
    }

    if ((rule.minimum_number || rule.maximum_number) &&
        rule.type != ValidationType::Integer &&
        rule.type != ValidationType::Number)
    {
      throw std::invalid_argument(
          "validation numeric range requires a number");
    }

    if (rule.element_type &&
        rule.type != ValidationType::Array)
    {
      throw std::invalid_argument(
          "element type requires an array rule");
    }

    if (rule.custom && rule.custom_message.empty())
    {
      throw std::invalid_argument(
          "custom validation message is empty");
    }

    rules_.push_back(std::move(rule));

    return *this;
  }

  Validation &Validation::apply(const ValidationRules &rules)
  {
    for (const auto &rule : rules.rules())
    {
      if (failed_)
        break;

      Json converted;
      const Json *value = nullptr;
      std::string field = rule.name;

      if (rule.source == ValidationSource::Body)
      {
        body_object();

        if (failed_)
          break;

        try
        {
          if (rule.name.front() == '/')
          {
            const Json::json_pointer pointer(rule.name);

            if (body_.contains(pointer))
              value = &body_.at(pointer);
          }
          else if (body_.contains(rule.name))
          {
            value = &body_.at(rule.name);
          }
        }
        catch (const Json::exception &)
        {
        }
      }
      else
      {
        field = std::string(
                    rule.source == ValidationSource::Query
                        ? "query."
                        : "param.") +
                rule.name;

        const auto text =
            rule.source == ValidationSource::Query
                ? request_.query_value(rule.name)
                : request_.param_value(rule.name);

        if (text)
        {
          if (rule.type == ValidationType::Integer)
          {
            std::int64_t number{};

            const auto parsed = std::from_chars(
                text->data(),
                text->data() + text->size(),
                number);

            if (parsed.ec != std::errc{} ||
                parsed.ptr != text->data() + text->size())
            {
              fail(field, "expected an integer");
              break;
            }

            converted = number;
          }
          else if (rule.type == ValidationType::Number)
          {
            double number{};

            const auto parsed = std::from_chars(
                text->data(),
                text->data() + text->size(),
                number);

            if (parsed.ec != std::errc{} ||
                parsed.ptr != text->data() + text->size() ||
                !std::isfinite(number))
            {
              fail(field, "expected a number");
              break;
            }

            converted = number;
          }
          else if (rule.type == ValidationType::Boolean)
          {
            if (*text == "true")
            {
              converted = true;
            }
            else if (*text == "false")
            {
              converted = false;
            }
            else
            {
              fail(field, "expected a boolean");
              break;
            }
          }
          else
          {
            converted = std::string(*text);
          }

          value = &converted;
        }
      }

      if (!value)
      {
        if (rule.required)
          fail(field, "field is required");

        continue;
      }

      if (!matches_type(*value, rule.type))
      {
        const char *name = "value";

        switch (rule.type)
        {
        case ValidationType::String:
          name = "string";
          break;

        case ValidationType::Integer:
          name = "integer";
          break;

        case ValidationType::Number:
          name = "number";
          break;

        case ValidationType::Boolean:
          name = "boolean";
          break;

        case ValidationType::Object:
          name = "object";
          break;

        case ValidationType::Array:
          name = "array";
          break;

        default:
          break;
        }

        fail(
            field,
            std::string("expected a ") + name);

        break;
      }

      if (rule.type == ValidationType::Number &&
          value->is_number_float() &&
          !std::isfinite(value->get<double>()))
      {
        fail(field, "expected a finite number");
        break;
      }

      if (rule.element_type)
      {
        for (std::size_t index = 0;
             index < value->size();
             ++index)
        {
          if (!matches_type(
                  (*value)[index],
                  *rule.element_type))
          {
            fail(
                field + "[" + std::to_string(index) + "]",
                "invalid array element type");

            break;
          }
        }

        if (failed_)
          break;
      }

      if (rule.minimum_length || rule.maximum_length)
      {
        const auto size =
            rule.type == ValidationType::String
                ? value->get_ref<const std::string &>().size()
                : value->size();

        if ((rule.minimum_length &&
             size < *rule.minimum_length) ||
            (rule.maximum_length &&
             size > *rule.maximum_length))
        {
          fail(
              field,
              "length is outside the allowed range");

          break;
        }
      }

      if (rule.minimum_number || rule.maximum_number)
      {
        const long double number =
            value->is_number_unsigned()
                ? static_cast<long double>(
                      value->get<std::uint64_t>())
            : value->is_number_integer()
                ? static_cast<long double>(
                      value->get<std::int64_t>())
                : static_cast<long double>(
                      value->get<double>());

        if ((rule.minimum_number &&
             number < *rule.minimum_number) ||
            (rule.maximum_number &&
             number > *rule.maximum_number))
        {
          fail(
              field,
              "number is outside the allowed range");

          break;
        }
      }

      if (!rule.allowed_values.empty())
      {
        bool allowed = false;

        for (const auto &candidate : rule.allowed_values)
        {
          if (*value == candidate)
          {
            allowed = true;
            break;
          }
        }

        if (!allowed)
        {
          fail(field, "value is not allowed");
          break;
        }
      }

      if (rule.custom && !rule.custom(*value))
      {
        fail(field, rule.custom_message);
        break;
      }
    }

    return *this;
  }

} // namespace rix
