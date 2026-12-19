#if !defined(RIX_ERRORS_HPP)
#define RIX_ERRORS_HPP

/**
 * @file Errors.hpp
 * @brief Error classification, handling, and validation exceptions for Rix.
 *
 * @details
 * Defines the public types used to represent and handle errors
 * encountered during HTTP request processing.
 *
 * Rix distinguishes between error classification, diagnostic
 * information, and the HTTP response returned to a client.
 *
 * This header provides:
 * - ErrorKind: Identifies the category of an error.
 * - ErrorContext: Contains information associated with an error.
 * - ErrorHandler: Defines a callback for producing error responses.
 * - ValidationFailure: Represents a request validation failure.
 *
 * Error handlers can use the supplied context to generate
 * application-specific HTTP responses.
 *
 * @par Security
 * Diagnostic information may contain implementation details
 * that should not be disclosed to remote clients.
 *
 * Exception details are intended for application diagnostics.
 * Default client responses do not include the stored exception.
 * Custom error handlers are responsible for controlling which
 * diagnostic information they expose.
 *
 * @see ErrorKind
 * @see ErrorContext
 * @see ErrorHandler
 * @see ValidationFailure
 */

#include <rix/Request.hpp>
#include <rix/Response.hpp>

#include <exception>
#include <functional>
#include <string>
#include <utility>

namespace rix
{
  /**
   * @brief Identifies the category of a request-processing error.
   *
   * @details
   * ErrorKind classifies errors encountered while processing
   * an HTTP request.
   *
   * The classification allows application code to distinguish
   * routing failures, request validation failures, and internal
   * errors without inspecting exception messages.
   *
   * @note
   * An error category is not itself an HTTP status code.
   * The response status is determined by the error-handling
   * implementation.
   *
   * @see ErrorContext
   * @see ErrorHandler
   */
  enum class ErrorKind
  {
    /**
     * @brief No matching resource or route was found.
     *
     * Represents a request for which the routing process
     * could not identify a matching resource.
     */
    NotFound,

    /**
     * @brief The requested HTTP method is not allowed.
     *
     * Indicates that the requested operation is not supported
     * for the matched resource.
     *
     * Information about permitted methods may be supplied
     * through ErrorContext::allowed_methods.
     */
    MethodNotAllowed,

    /**
     * @brief The request failed application validation.
     *
     * Represents invalid request data, such as a missing
     * required field or a value that violates a constraint.
     *
     * Additional information may be available through
     * ErrorContext::field and ErrorContext::message.
     */
    Validation,

    /**
     * @brief An internal error occurred during request processing.
     *
     * Represents an error that does not belong to the other
     * defined categories.
     *
     * Additional diagnostic information may be available
     * through ErrorContext::exception.
     */
    Internal
  };

  /**
   * @brief Contains diagnostic information about a request error.
   *
   * @details
   * ErrorContext provides structured information describing
   * an error encountered during HTTP request processing.
   *
   * It associates an ErrorKind with optional contextual
   * information, including permitted HTTP methods, a field
   * name, a descriptive message, and an exception.
   *
   * Not every field is relevant to every error category.
   * Applications should inspect the error kind before
   * interpreting category-specific information.
   *
   * @par Default state
   * A default-constructed ErrorContext contains:
   * - ErrorKind::Internal as its classification.
   * - Empty strings for allowed_methods, field, and message.
   * - An empty std::exception_ptr.
   *
   * @par Example
   * @code{.cpp}
   * rix::ErrorContext context;
   *
   * context.kind = rix::ErrorKind::Validation;
   * context.field = "email";
   * context.message = "Email address is required";
   *
   * if (context.kind == rix::ErrorKind::Validation)
   * {
   *   // Handle the validation error.
   * }
   * @endcode
   *
   * @warning
   * Diagnostic messages and exceptions must not be exposed
   * directly to untrusted clients without appropriate
   * application-level filtering.
   *
   * @see ErrorKind
   * @see ErrorHandler
   */
  struct ErrorContext
  {
    /**
     * @brief Classification of the error.
     *
     * @details
     * Identifies the category to which this error belongs.
     *
     * Defaults to ErrorKind::Internal.
     *
     * @see ErrorKind
     */
    ErrorKind kind{ErrorKind::Internal};

    /**
     * @brief Information about permitted HTTP methods.
     *
     * @details
     * Carries method-related information that may be relevant
     * when the error kind is ErrorKind::MethodNotAllowed.
     *
     * The representation and formatting of this string
     * are determined by the error-producing component.
     *
     * An empty string indicates that no method information
     * has been supplied in this context.
     *
     * @see ErrorKind::MethodNotAllowed
     */
    std::string allowed_methods;

    /**
     * @brief Name of the field associated with an error.
     *
     * @details
     * Identifies the request field associated with a
     * validation failure when such information is available.
     *
     * For example, this property may contain "email"
     * when an email field fails validation.
     *
     * An empty string means that no field name has been
     * supplied.
     *
     * @see ErrorKind::Validation
     * @see ValidationFailure::field()
     */
    std::string field;

    /**
     * @brief Human-readable diagnostic message.
     *
     * @details
     * Contains additional information describing the error.
     *
     * The message may provide useful context for logging,
     * debugging, or application-specific error handling.
     *
     * An empty string means that no message has been supplied.
     *
     * @warning
     * The message is diagnostic information and must not
     * automatically be considered safe for client responses.
     *
     * @see ValidationFailure::message()
     */
    std::string message;

    /**
     * @brief Optional exception associated with the error.
     *
     * @details
     * Stores a std::exception_ptr that may refer to an
     * exception captured during request processing.
     *
     * An exception pointer allows diagnostic code to
     * retain and subsequently examine an exception
     * without immediately rethrowing it.
     *
     * A default-constructed exception pointer is empty.
     *
     * When an exception is available, application code
     * may inspect it using std::rethrow_exception.
     *
     * @warning
     * Exception details are intended for application
     * diagnostics. Default client responses never include
     * the stored exception.
     *
     * @note
     * Custom handlers must independently ensure that
     * sensitive exception information is not disclosed
     * in HTTP responses.
     */
    std::exception_ptr exception;
  };

  /**
   * @brief Callback type for handling request-processing errors.
   *
   * @details
   * ErrorHandler defines a callable object that receives
   * the request associated with an error and its diagnostic
   * context.
   *
   * The callback returns a Response that can be used
   * as the HTTP response for the error.
   *
   * Applications can use this interface to customize error
   * responses based on the error classification and the
   * information available in ErrorContext.
   *
   * @par Parameters
   * - request: Const reference to the associated HTTP request.
   * - context: Const reference to the error information.
   *
   * @par Return value
   * A Response representing the result of error handling.
   *
   * @par Lifetime
   * The Request is borrowed during callback execution.
   * The handler does not acquire ownership of the Request
   * through this interface.
   *
   * The callback must not retain a reference or pointer
   * to the Request beyond its valid lifetime.
   *
   * @warning
   * Custom error handlers are responsible for ensuring
   * that generated responses do not expose sensitive
   * diagnostic or exception information.
   *
   * @see Request
   * @see Response
   * @see ErrorContext
   */
  using ErrorHandler =
      std::function<Response(const Request &, const ErrorContext &)>;

  /**
   * @brief Exception representing a request validation failure.
   *
   * @details
   * ValidationFailure provides a structured way to describe
   * an invalid request field or value.
   *
   * The exception contains:
   * - The name of the field associated with the failure.
   * - A human-readable message describing the failure.
   *
   * ValidationFailure inherits from std::exception,
   * allowing it to participate in standard C++ exception
   * handling.
   *
   * Its what() method returns a fixed diagnostic string.
   * The field name and detailed message are available
   * separately through field() and message().
   *
   * @par Example
   * @code{.cpp}
   * try
   * {
   *   throw rix::ValidationFailure(
   *       "email",
   *       "Email address is required"
   *   );
   * }
   * catch (const rix::ValidationFailure &error)
   * {
   *   const auto &field = error.field();
   *   const auto &message = error.message();
   *
   *   // Inspect or log the validation failure.
   * }
   * @endcode
   *
   * @note
   * Constructing or throwing a ValidationFailure does not
   * itself generate an HTTP response. Response generation
   * depends on the application's error-handling mechanism.
   *
   * @see ErrorKind::Validation
   * @see ErrorContext
   */
  class ValidationFailure final : public std::exception
  {
  public:
    /**
     * @brief Constructs a validation failure.
     *
     * @details
     * Initializes the exception with a field name and
     * an explanatory diagnostic message.
     *
     * Both arguments are accepted by value and moved
     * into the exception's internal string members.
     *
     * @param field
     *   Name of the field associated with the failure.
     *
     * @param message
     *   Human-readable description of the validation failure.
     */
    ValidationFailure(std::string field, std::string message)
        : field_(std::move(field)),
          message_(std::move(message))
    {
    }

    /**
     * @brief Returns the field associated with the failure.
     *
     * @return
     * Const reference to the stored field name.
     *
     * @note
     * The returned reference is valid only while the
     * referenced string remains alive and unchanged
     * by operations affecting its owning object.
     */
    [[nodiscard]]
    const std::string &field() const noexcept
    {
      return field_;
    }

    /**
     * @brief Returns the validation failure message.
     *
     * @return
     * Const reference to the stored diagnostic message.
     *
     * @note
     * The returned reference does not transfer ownership
     * of the stored string to the caller.
     */
    [[nodiscard]]
    const std::string &message() const noexcept
    {
      return message_;
    }

    /**
     * @brief Returns a generic description of the exception.
     *
     * @details
     * Overrides std::exception::what() and returns
     * a fixed null-terminated diagnostic string.
     *
     * The returned text does not contain the field name
     * or the detailed validation message.
     *
     * To access those values, use field() and message().
     *
     * @return
     * The string literal "request validation failed".
     *
     * @see field()
     * @see message()
     */
    const char *what() const noexcept override
    {
      return "request validation failed";
    }

  private:
    /**
     * @brief Stored name of the invalid request field.
     */
    std::string field_;

    /**
     * @brief Stored validation failure description.
     */
    std::string message_;
  };

} // namespace rix

#endif // RIX_ERRORS_HPP
