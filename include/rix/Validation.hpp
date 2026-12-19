#if !defined(RIX_VALIDATION_HPP)
#define RIX_VALIDATION_HPP

/**
 * @file Validation.hpp
 * @brief Request data validation and structured validation failures.
 *
 * @details
 * Defines the Validation interface used to verify incoming
 * HTTP request data before application processing.
 *
 * Validation supports:
 * - JSON object validation.
 * - Required JSON fields.
 * - JSON string types and length constraints.
 * - Signed and unsigned integer range validation.
 * - JSON boolean values.
 * - Route parameter validation.
 * - Query parameter validation.
 * - Reusable validation rules.
 * - Structured validation error reporting.
 *
 * @par Validation model
 * Rules are evaluated sequentially through a fluent interface.
 *
 * The first validation failure is recorded. Once a failure
 * occurs, subsequent validation operations do not replace
 * the original failure.
 *
 * @par JSON processing
 * JSON parsing is performed lazily when a body validation
 * operation first requires the parsed request body.
 *
 * A valid JSON object is required for body-field validation.
 *
 * @par Error handling
 * Applications can inspect validation results through
 * error() or raise a ValidationFailure through
 * require_valid().
 *
 * @par Security
 * Validation helps reject malformed or unexpected request
 * data but does not replace authentication, authorization,
 * or application-specific business constraints.
 *
 * @see Validation
 * @see ValidationRules
 * @see ValidationFailure
 * @see Request
 */

#include <rix/Request.hpp>
#include <rix/Response.hpp>
#include <rix/Errors.hpp>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace rix
{
  /**
   * @brief Forward declaration of reusable validation rules.
   *
   * @details
   * ValidationRules represents a separately defined set
   * of validation rules that can be applied through
   * Validation::apply().
   *
   * @see Validation::apply()
   */
  class ValidationRules;

  /**
   * @brief Validates request data using a fluent interface.
   *
   * @details
   * Validation provides a collection of operations for
   * validating JSON request bodies, route parameters,
   * and query parameters.
   *
   * Each operation returns a reference to the same
   * Validation instance, allowing rules to be chained.
   *
   * @par First-failure behavior
   * Validation retains the first recorded failure.
   *
   * Once validation fails, later rules do not overwrite
   * the stored field name or diagnostic message.
   *
   * This provides a deterministic first-error result
   * for a given sequence of validation rules.
   *
   * @par Lazy JSON parsing
   * The JSON request body is parsed only when a body
   * validation operation requires it.
   *
   * The parsing result is stored within the validator.
   * Subsequent body validation operations reuse it.
   *
   * @par Request ownership
   * Validation stores a const reference to Request.
   *
   * The referenced Request must remain alive throughout
   * the lifetime of the Validation instance.
   *
   * The parsed JSON value and diagnostic strings are
   * owned by the validator.
   *
   * @par Error reporting
   * Two error-reporting mechanisms are available:
   *
   * - error(): Returns an optional HTTP 400 response.
   * - require_valid(): Throws ValidationFailure on failure.
   *
   * @par Example
   * @code{.cpp}
   * rix::Validation validation(request);
   *
   * validation.body_object()
   *           .string("name", 1, 100)
   *           .integer("age", 0, 150)
   *           .boolean("active");
   *
   * if (auto error = validation.error())
   * {
   *   return std::move(*error);
   * }
   *
   * // The validated JSON object is available.
   * const rix::Json &data = validation.value();
   * @endcode
   *
   * @par Thread safety
   * Validation maintains mutable state and does not
   * provide synchronization for concurrent operations
   * on the same instance.
   *
   * @warning
   * A successful validation does not establish that
   * request data is authorized or safe for every
   * application-specific operation.
   *
   * @see Request
   * @see ValidationRules
   * @see ValidationFailure
   */
  class Validation final
  {
  public:
    /**
     * @brief Constructs a validator for an HTTP request.
     *
     * @details
     * Associates the validator with an existing Request.
     *
     * The request is borrowed rather than copied.
     *
     * JSON parsing is not performed by this constructor.
     *
     * @param request
     *   Request whose data will be validated.
     *
     * @pre
     * The request must remain alive while the validator
     * accesses it.
     *
     * @note
     * The initial validator state contains no recorded
     * failure and no loaded JSON body.
     */
    explicit Validation(const Request &request)
        : request_(request)
    {
    }

    /**
     * @brief Requires the request body to be a JSON object.
     *
     * @details
     * Attempts to parse the request body as JSON and
     * verifies that the resulting value is an object.
     *
     * Parsing is performed only once per validator.
     *
     * If the body cannot be parsed or the parsed value
     * is not a JSON object, validation fails.
     *
     * The recorded error is:
     *
     * - Field: "body".
     * - Message: "expected a JSON object".
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par State behavior
     * If a failure has already been recorded, or the
     * body has already been loaded, this operation
     * returns without repeating parsing.
     *
     * @par Example
     * @code{.cpp}
     * rix::Validation validation(request);
     *
     * validation.body_object();
     *
     * if (auto error = validation.error())
     * {
     *   return std::move(*error);
     * }
     * @endcode
     *
     * @note
     * Valid JSON arrays, strings, numbers, booleans,
     * and null values do not satisfy this requirement.
     *
     * @see Request::json_body()
     * @see value()
     */
    Validation &body_object()
    {
      if (failed_ || loaded_)
        return *this;

      loaded_ = true;

      auto parsed = request_.json_body();

      if (!parsed || !parsed->is_object())
      {
        fail("body", "expected a JSON object");
        return *this;
      }

      body_ = std::move(*parsed);
      return *this;
    }

    /**
     * @brief Requires a named field in the JSON object.
     *
     * @details
     * Ensures that the request body is a JSON object
     * and contains the specified member.
     *
     * The body is loaded automatically when necessary.
     *
     * If the member is absent, validation fails with:
     *
     * - Field: the supplied field name.
     * - Message: "field is required".
     *
     * @param field
     *   Name of the required JSON object member.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Example
     * @code{.cpp}
     * validation.required("email");
     * @endcode
     *
     * @note
     * Presence is different from value validation.
     *
     * A member containing JSON null is still present.
     * Use a type-specific rule when its value must
     * satisfy a particular type.
     *
     * @see string()
     * @see integer()
     * @see boolean()
     */
    Validation &required(std::string_view field)
    {
      body_object();

      if (!failed_ && !body_.contains(std::string(field)))
        fail(field, "field is required");

      return *this;
    }

    /**
     * @brief Validates a required JSON string field.
     *
     * @details
     * Requires the specified JSON member to exist
     * and contain a string.
     *
     * The string length must be within the inclusive
     * range defined by minimum and maximum.
     *
     * @param field
     *   Name of the JSON member to validate.
     *
     * @param minimum
     *   Minimum permitted string length.
     *   Defaults to zero.
     *
     * @param maximum
     *   Maximum permitted string length.
     *   Defaults to 65536.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure messages
     * - Missing field: "field is required".
     * - Wrong type: "expected a string".
     * - Invalid length:
     *   "string length is outside the allowed range".
     *
     * @par Length semantics
     * Length is measured using std::string::size().
     *
     * This is the number of bytes in the stored string,
     * not necessarily the number of Unicode characters
     * or user-perceived characters.
     *
     * @par Example
     * @code{.cpp}
     * validation.string("username", 3, 32);
     * @endcode
     *
     * @note
     * This rule validates type and length only.
     *
     * It does not automatically validate email formats,
     * permitted character sets, or other string semantics.
     *
     * @see required()
     */
    Validation &string(
        std::string_view field,
        std::size_t minimum = 0,
        std::size_t maximum = 65536)
    {
      required(field);

      if (failed_)
        return *this;

      const auto &value = body_.at(std::string(field));

      if (!value.is_string())
      {
        fail(field, "expected a string");
      }
      else if (
          value.get_ref<const std::string &>().size() < minimum ||
          value.get_ref<const std::string &>().size() > maximum)
      {
        fail(field, "string length is outside the allowed range");
      }

      return *this;
    }

    /**
     * @brief Validates a required JSON integer field.
     *
     * @details
     * Requires the specified JSON member to contain
     * an integer within an inclusive numeric range.
     *
     * Both signed and unsigned JSON integer values
     * are supported by the underlying implementation.
     *
     * Unsigned values are checked separately to avoid
     * converting values that cannot be represented
     * by std::int64_t.
     *
     * @param field
     *   Name of the JSON member to validate.
     *
     * @param minimum
     *   Minimum permitted integer value.
     *   Defaults to INT64_MIN.
     *
     * @param maximum
     *   Maximum permitted integer value.
     *   Defaults to INT64_MAX.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure messages
     * - Missing field: "field is required".
     * - Wrong type: "expected an integer".
     * - Invalid range:
     *   "integer is outside the allowed range".
     *
     * @par Numeric safety
     * An unsigned integer exceeding the permitted
     * signed maximum is rejected without a narrowing
     * conversion to std::int64_t.
     *
     * Floating-point JSON values are not accepted
     * by this integer validation rule.
     *
     * @par Example
     * @code{.cpp}
     * validation.integer("age", 0, 150);
     * validation.integer("quantity", 1, 10000);
     * @endcode
     *
     * @note
     * This function does not convert numeric strings
     * into integer values.
     *
     * @see required()
     */
    Validation &integer(
        std::string_view field,
        std::int64_t minimum =
            std::numeric_limits<std::int64_t>::min(),
        std::int64_t maximum =
            std::numeric_limits<std::int64_t>::max())
    {
      required(field);

      if (failed_)
        return *this;

      const auto &value = body_.at(std::string(field));

      if (!value.is_number_integer())
      {
        fail(field, "expected an integer");
      }
      else if (value.is_number_unsigned())
      {
        const auto number = value.get<std::uint64_t>();

        if (maximum < 0 ||
            number > static_cast<std::uint64_t>(maximum) ||
            (minimum > 0 &&
             number < static_cast<std::uint64_t>(minimum)))
        {
          fail(field, "integer is outside the allowed range");
        }
      }
      else
      {
        const auto number = value.get<std::int64_t>();

        if (number < minimum || number > maximum)
          fail(field, "integer is outside the allowed range");
      }

      return *this;
    }

    /**
     * @brief Validates a required JSON boolean field.
     *
     * @details
     * Requires the specified JSON member to exist
     * and contain a boolean value.
     *
     * Only JSON true and false values satisfy
     * this requirement.
     *
     * @param field
     *   Name of the JSON member to validate.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure messages
     * - Missing field: "field is required".
     * - Wrong type: "expected a boolean".
     *
     * @par Example
     * @code{.cpp}
     * validation.boolean("enabled");
     * @endcode
     *
     * @note
     * Numeric values such as 0 and 1, or strings
     * such as "true", are not converted to booleans.
     *
     * @see required()
     */
    Validation &boolean(std::string_view field)
    {
      required(field);

      if (!failed_ &&
          !body_.at(std::string(field)).is_boolean())
      {
        fail(field, "expected a boolean");
      }

      return *this;
    }

    /**
     * @brief Validates a named route parameter as a text token.
     *
     * @details
     * Retrieves the route parameter through Request::param()
     * and validates its length and permitted characters.
     *
     * The accepted character set consists of characters
     * accepted by std::isalnum, plus '-' and '_'.
     *
     * std::isalnum follows the active C character
     * classification locale.
     *
     * @param name
     *   Name of the route parameter.
     *
     * @param minimum
     *   Minimum permitted byte length.
     *   Defaults to 1.
     *
     * @param maximum
     *   Maximum permitted byte length.
     *   Defaults to 128.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure context
     * The field name is constructed as "param.<name>".
     *
     * @par Example
     * @code{.cpp}
     * validation.param("id", 1, 64);
     * @endcode
     *
     * @note
     * Request::param() returns an empty view when no
     * value is available.
     *
     * With the default minimum of 1, an absent or
     * empty parameter fails length validation.
     *
     * @warning
     * This is token validation, not path normalization
     * or filesystem path validation.
     *
     * @see query()
     * @see check_text()
     */
    Validation &param(
        std::string_view name,
        std::size_t minimum = 1,
        std::size_t maximum = 128)
    {
      return check_text(
          "param",
          name,
          request_.param(name),
          minimum,
          maximum);
    }

    /**
     * @brief Validates a named query parameter as a text token.
     *
     * @details
     * Retrieves the query value through Request::query()
     * and applies the same length and character
     * restrictions as param().
     *
     * Accepted characters are those recognized by
     * std::isalnum, '-' and '_'.
     *
     * @param name
     *   Name of the query parameter.
     *
     * @param minimum
     *   Minimum permitted byte length.
     *   Defaults to 1.
     *
     * @param maximum
     *   Maximum permitted byte length.
     *   Defaults to 128.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure context
     * The field name is constructed as "query.<name>".
     *
     * @par Example
     * @code{.cpp}
     * validation.query("sort", 1, 32);
     * @endcode
     *
     * @note
     * This validation uses Request::query(), not
     * Request::query_value().
     *
     * Consequently, it does not independently distinguish
     * an absent parameter from a present empty value.
     *
     * If minimum is zero, an empty result passes the
     * length and character checks.
     *
     * @see param()
     * @see check_text()
     */
    Validation &query(
        std::string_view name,
        std::size_t minimum = 1,
        std::size_t maximum = 128)
    {
      return check_text(
          "query",
          name,
          request_.query(name),
          minimum,
          maximum);
    }

    /**
     * @brief Returns the validator's stored JSON body.
     *
     * @details
     * Provides read-only access to the JSON value
     * stored within the Validation instance.
     *
     * After successful body_object() validation,
     * this value contains the parsed JSON object.
     *
     * @return
     *   Const reference to the internally stored Json.
     *
     * @par Lifetime
     * The returned reference is valid only while the
     * Validation instance and its stored value remain alive.
     *
     * @note
     * This function does not perform validation.
     *
     * Calling it before loading the JSON body does
     * not cause the body to be parsed.
     *
     * @warning
     * Callers must verify validation success before
     * assuming the stored value has a required shape.
     *
     * @see body_object()
     * @see require_valid()
     */
    [[nodiscard]]
    const Json &value() const noexcept
    {
      return body_;
    }

    /**
     * @brief Applies a reusable collection of validation rules.
     *
     * @details
     * Applies rules represented by a ValidationRules object
     * to this validator.
     *
     * The detailed rule evaluation and supported rule types
     * are defined by the ValidationRules implementation.
     *
     * @param rules
     *   Reusable validation rules to apply.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @note
     * ValidationRules is declared separately.
     *
     * Its evaluation semantics must be documented
     * alongside the corresponding implementation.
     *
     * @see ValidationRules
     */
    Validation &apply(const ValidationRules &rules);

    /**
     * @brief Throws an exception if validation has failed.
     *
     * @details
     * Examines the recorded validation state.
     *
     * If validation has failed, throws ValidationFailure
     * containing the first failed field and its message.
     *
     * Otherwise, returns normally.
     *
     * @throws ValidationFailure
     *   If any validation operation recorded a failure.
     *
     * @par Example
     * @code{.cpp}
     * rix::Validation validation(request);
     *
     * validation.string("email", 1, 254);
     * validation.require_valid();
     *
     * // Execution continues if validation succeeded.
     * @endcode
     *
     * @par Application error handling
     * This operation can be used inside an App handler
     * to propagate validation failures to the application's
     * configured validation error handler.
     *
     * The surrounding application must provide the
     * corresponding exception-handling integration.
     *
     * @note
     * This function does not itself construct or send
     * an HTTP response.
     *
     * @warning
     * If no appropriate exception handler intercepts
     * ValidationFailure, the exception propagates
     * through the calling C++ code.
     *
     * @see ValidationFailure
     * @see error()
     * @see App
     */
    void require_valid() const
    {
      if (failed_)
        throw ValidationFailure(field_, message_);
    }

    /**
     * @brief Returns an HTTP response for a validation failure.
     *
     * @details
     * Converts the recorded validation failure into
     * a structured HTTP response.
     *
     * If validation succeeded, returns std::nullopt.
     *
     * If validation failed, returns an HTTP 400 response
     * containing a JSON object with:
     *
     * - error: "validation_failed".
     * - field: The first failed field.
     * - message: The associated diagnostic message.
     *
     * @return
     *   std::nullopt when no failure was recorded,
     *   or a Response containing the validation error.
     *
     * @par Example
     * @code{.cpp}
     * rix::Validation validation(request);
     *
     * validation.required("username")
     *           .string("username", 3, 32);
     *
     * if (auto error = validation.error())
     * {
     *   return std::move(*error);
     * }
     * @endcode
     *
     * @note
     * This method does not throw ValidationFailure.
     *
     * It constructs the response directly.
     *
     * @warning
     * The field name and message become part of the
     * client-visible JSON response.
     *
     * Avoid placing sensitive implementation details
     * in validation diagnostics.
     *
     * @see require_valid()
     * @see ValidationFailure
     */
    [[nodiscard]]
    std::optional<Response> error() const
    {
      if (!failed_)
        return std::nullopt;

      Response result;

      result.status(400).json(
          "error", "validation_failed",
          "field", field_,
          "message", message_);

      return result;
    }

  private:
    /**
     * @brief Records the first validation failure.
     *
     * @details
     * Stores the supplied field name and diagnostic
     * message only when no previous failure exists.
     *
     * Once a failure is recorded, subsequent calls
     * preserve the existing failure information.
     *
     * @param field
     *   Name identifying the failed field or input.
     *
     * @param message
     *   Human-readable explanation of the failure.
     *
     * @post
     * If no failure existed before the call, failed_
     * becomes true and the diagnostic strings are stored.
     *
     * @note
     * This method does not construct an HTTP response
     * or throw ValidationFailure.
     */
    void fail(
        std::string_view field,
        std::string_view message)
    {
      if (failed_)
        return;

      failed_ = true;
      field_ = field;
      message_ = message;
    }

    /**
     * @brief Validates a route or query value as a text token.
     *
     * @details
     * Performs the common validation used by param()
     * and query().
     *
     * Validation consists of two stages:
     *
     * 1. Verify that the byte length is within the
     *    inclusive minimum and maximum range.
     *
     * 2. Verify that every byte is accepted by
     *    std::isalnum or equals '-' or '_'.
     *
     * Only the first failure is recorded.
     *
     * @param kind
     *   Diagnostic category, such as "param" or "query".
     *
     * @param name
     *   Name of the value being validated.
     *
     * @param value
     *   Text value to inspect.
     *
     * @param minimum
     *   Minimum permitted byte length.
     *
     * @param maximum
     *   Maximum permitted byte length.
     *
     * @return
     *   Reference to this Validation instance.
     *
     * @par Failure messages
     * Invalid length:
     * "value length is outside the allowed range".
     *
     * Invalid character:
     * "expected an alphanumeric token".
     *
     * @par Character classification
     * std::isalnum operates on unsigned character values
     * and follows the active C locale.
     *
     * This is not Unicode-aware character validation.
     *
     * @note
     * The function validates only the supplied view.
     * It does not independently test parameter presence.
     *
     * @see param()
     * @see query()
     */
    Validation &check_text(
        std::string_view kind,
        std::string_view name,
        std::string_view value,
        std::size_t minimum,
        std::size_t maximum)
    {
      if (failed_)
        return *this;

      if (value.size() < minimum ||
          value.size() > maximum)
      {
        fail(
            std::string(kind) + "." + std::string(name),
            "value length is outside the allowed range");

        return *this;
      }

      for (const unsigned char ch : value)
      {
        if (!(std::isalnum(ch) ||
              ch == '-' ||
              ch == '_'))
        {
          fail(
              std::string(kind) + "." + std::string(name),
              "expected an alphanumeric token");

          break;
        }
      }

      return *this;
    }

    /**
     * @brief Borrowed reference to the HTTP request.
     *
     * @details
     * The Request is not owned by Validation.
     *
     * Its lifetime must cover all operations that
     * access request data through the validator.
     */
    const Request &request_;

    /**
     * @brief Parsed JSON request body owned by the validator.
     *
     * @details
     * Initialized to the default Json value.
     *
     * Populated when body_object() successfully loads
     * and verifies a JSON object.
     */
    Json body_{};

    /**
     * @brief Indicates whether JSON loading was attempted.
     *
     * @details
     * Prevents repeated attempts to load the same
     * request body.
     *
     * Defaults to false.
     */
    bool loaded_{};

    /**
     * @brief Indicates whether validation has failed.
     *
     * @details
     * Once set to true, later validation rules preserve
     * the first failure.
     *
     * Defaults to false.
     */
    bool failed_{};

    /**
     * @brief Name of the first field that failed validation.
     */
    std::string field_;

    /**
     * @brief Diagnostic message for the first failure.
     */
    std::string message_;
  };

} // namespace rix

#endif // RIX_VALIDATION_HPP
