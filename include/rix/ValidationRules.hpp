#if !defined(RIX_VALIDATION_RULES_HPP)
#define RIX_VALIDATION_RULES_HPP

/**
 * @file ValidationRules.hpp
 * @brief Declarative and reusable request validation rules for Rix.
 *
 * @details
 * Defines the configuration types used to describe reusable
 * validation rules for incoming HTTP request data.
 *
 * Rules can target:
 * - JSON request-body values.
 * - URL query parameters.
 * - Route parameters.
 *
 * A rule can specify an expected value type, whether a value
 * is required, length and numeric constraints, permitted
 * values, array element types, and a custom validator.
 *
 * This header provides:
 * - ValidationSource: Identifies the source of input data.
 * - ValidationType: Identifies an expected JSON value type.
 * - ValidationRule: Describes one validation rule.
 * - ValidationRules: Stores an ordered collection of rules.
 *
 * @par Declaration and execution
 * ValidationRule describes validation requirements.
 * It does not execute validation by itself.
 *
 * ValidationRules stores rule definitions that can be
 * passed to the request validation interface.
 *
 * @par JSON Pointer
 * Body rules may identify nested JSON values using
 * JSON Pointer syntax.
 *
 * A name beginning with '/' denotes a JSON Pointer.
 * Other body names identify top-level object members.
 *
 * @par Security
 * Validation rules help enforce expected input structure
 * and constraints.
 *
 * They do not replace authentication, authorization,
 * or application-specific security decisions.
 *
 * Custom validators must treat request-derived values
 * as untrusted input.
 *
 * @see ValidationSource
 * @see ValidationType
 * @see ValidationRule
 * @see ValidationRules
 */

#include <rix/Json.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rix
{
  /**
   * @brief Identifies the request data source for a validation rule.
   *
   * @details
   * ValidationSource determines which part of an HTTP request
   * a validation rule is intended to examine.
   *
   * The supported sources are the JSON request body,
   * URL query parameters, and route parameters.
   *
   * @see ValidationRule::source
   */
  enum class ValidationSource
  {
    /**
     * @brief Validates data from the request body.
     *
     * @details
     * Body rules identify values by top-level member names
     * or JSON Pointers beginning with '/'.
     */
    Body,

    /**
     * @brief Validates a URL query parameter.
     *
     * @details
     * Identifies a value supplied through the query
     * component of an HTTP request target.
     */
    Query,

    /**
     * @brief Validates a route parameter.
     *
     * @details
     * Identifies a parameter captured from the
     * application's matched route pattern.
     */
    Param
  };

  /**
   * @brief Specifies the expected type of a validated value.
   *
   * @details
   * ValidationType describes the JSON value category
   * required by a validation rule.
   *
   * The type can be used for individual values and,
   * through ValidationRule::element_type, for elements
   * contained in JSON arrays.
   *
   * @note
   * Type validation is separate from presence checks.
   * The required property controls whether a value
   * must be present.
   *
   * @see ValidationRule::type
   * @see ValidationRule::element_type
   */
  enum class ValidationType
  {
    /**
     * @brief Does not request a specific value type.
     *
     * @details
     * Represents an unconstrained type selection.
     *
     * Other configured constraints may still apply.
     */
    Any,

    /**
     * @brief Expects a JSON string value.
     */
    String,

    /**
     * @brief Expects a JSON integer value.
     *
     * @note
     * Integer range checking and treatment of signed
     * and unsigned representations are implementation
     * responsibilities.
     */
    Integer,

    /**
     * @brief Expects a JSON numeric value.
     *
     * @details
     * Represents a general numeric type requirement,
     * distinct from the integer-only requirement.
     */
    Number,

    /**
     * @brief Expects a JSON boolean value.
     */
    Boolean,

    /**
     * @brief Expects a JSON object value.
     */
    Object,

    /**
     * @brief Expects a JSON array value.
     *
     * @see ValidationRule::element_type
     */
    Array
  };

  /**
   * @brief Describes validation requirements for one request value.
   *
   * @details
   * ValidationRule is a configuration structure describing
   * the requirements applied to a selected input value.
   *
   * The source and name identify the value to validate.
   * Additional properties specify type, presence,
   * length, numeric, membership, and custom constraints.
   *
   * @par Default configuration
   * A default-constructed rule has:
   * - Source: ValidationSource::Body.
   * - Name: empty.
   * - Type: ValidationType::Any.
   * - Required: true.
   * - No length constraints.
   * - No numeric constraints.
   * - No array element-type constraint.
   * - No allowed-values restriction.
   * - No custom validation callback.
   * - Custom failure message: "custom validation failed".
   *
   * @par Body value selection
   * For body rules, name identifies either a top-level
   * JSON object member or a JSON Pointer beginning with '/'.
   *
   * JSON Pointer allows a rule to describe a nested value,
   * for example "/user/profile/name".
   *
   * JSON Pointer escaping and navigation behavior must
   * follow the parser's applicable rules.
   *
   * @par Optional constraints
   * std::optional properties express whether a particular
   * constraint has been configured.
   *
   * An empty optional indicates that the corresponding
   * constraint has not been supplied.
   *
   * @par Custom validation
   * A custom callback receives a const Json reference
   * and returns a boolean result.
   *
   * The callback's interpretation and error integration
   * are determined by the validation implementation.
   *
   * @par Example
   * @code{.cpp}
   * rix::ValidationRule rule;
   *
   * rule.source = rix::ValidationSource::Body;
   * rule.name = "/user/name";
   * rule.type = rix::ValidationType::String;
   * rule.required = true;
   * rule.minimum_length = 1;
   * rule.maximum_length = 100;
   * @endcode
   *
   * @warning
   * Validation rules must not be interpreted as
   * authorization policies.
   *
   * @see ValidationRules
   * @see ValidationSource
   * @see ValidationType
   */
  struct ValidationRule
  {
    /**
     * @brief Selects the source of the value to validate.
     *
     * @details
     * Determines whether the rule targets the JSON body,
     * a query parameter, or a route parameter.
     *
     * Defaults to ValidationSource::Body.
     *
     * @see ValidationSource
     */
    ValidationSource source{ValidationSource::Body};

    /**
     * @brief Identifies the value to validate.
     *
     * @details
     * For body rules, identifies a top-level JSON member
     * or a JSON Pointer beginning with '/'.
     *
     * For query and route parameter rules, identifies
     * the associated parameter name.
     *
     * Defaults to an empty string.
     *
     * @par Example
     * @code{.cpp}
     * rule.name = "email";
     *
     * // Nested JSON body value:
     * rule.name = "/user/contact/email";
     * @endcode
     *
     * @note
     * This property specifies the value's location.
     * It does not establish the validity of the name.
     *
     * @see source
     */
    std::string name;

    /**
     * @brief Specifies the expected value type.
     *
     * @details
     * Determines the JSON type category required
     * by the validation rule.
     *
     * Defaults to ValidationType::Any.
     *
     * @par Example
     * @code{.cpp}
     * rule.type = rix::ValidationType::String;
     * @endcode
     *
     * @see ValidationType
     * @see element_type
     */
    ValidationType type{ValidationType::Any};

    /**
     * @brief Specifies whether the selected value is required.
     *
     * @details
     * Expresses the presence requirement for the value
     * identified by source and name.
     *
     * Defaults to true.
     *
     * @par Example
     * @code{.cpp}
     * rule.required = false;
     * @endcode
     *
     * @note
     * The treatment of absent optional values and
     * present JSON null values must be defined by
     * the validation evaluator.
     *
     * @see source
     * @see name
     */
    bool required{true};

    /**
     * @brief Optional minimum length constraint.
     *
     * @details
     * Configures a lower length bound for values
     * to which length validation applies.
     *
     * The limit is represented by std::size_t.
     *
     * Defaults to std::nullopt.
     *
     * @par Example
     * @code{.cpp}
     * rule.minimum_length = 3;
     * @endcode
     *
     * @note
     * The evaluator defines which value types support
     * length constraints and the precise measurement
     * used for each supported type.
     *
     * @see maximum_length
     */
    std::optional<std::size_t> minimum_length;

    /**
     * @brief Optional maximum length constraint.
     *
     * @details
     * Configures an upper length bound for values
     * to which length validation applies.
     *
     * Defaults to std::nullopt.
     *
     * @par Example
     * @code{.cpp}
     * rule.maximum_length = 128;
     * @endcode
     *
     * @note
     * The handling of an incompatible minimum and
     * maximum requires validation by the evaluator.
     *
     * @see minimum_length
     */
    std::optional<std::size_t> maximum_length;

    /**
     * @brief Optional minimum numeric value.
     *
     * @details
     * Configures a lower numeric bound for the
     * selected value.
     *
     * The bound is represented as double.
     *
     * Defaults to std::nullopt.
     *
     * @par Example
     * @code{.cpp}
     * rule.minimum_number = 0.0;
     * @endcode
     *
     * @note
     * Conversion and comparison rules for numeric
     * JSON representations are determined by
     * the validation evaluator.
     *
     * @see maximum_number
     * @see type
     */
    std::optional<double> minimum_number;

    /**
     * @brief Optional maximum numeric value.
     *
     * @details
     * Configures an upper numeric bound for the
     * selected value.
     *
     * The bound is represented as double.
     *
     * Defaults to std::nullopt.
     *
     * @par Example
     * @code{.cpp}
     * rule.maximum_number = 100.0;
     * @endcode
     *
     * @warning
     * Floating-point bounds require care when
     * validating large integers or values whose
     * exact representation matters.
     *
     * @see minimum_number
     */
    std::optional<double> maximum_number;

    /**
     * @brief Optional type requirement for array elements.
     *
     * @details
     * Specifies a ValidationType that every element
     * of a validated array is expected to satisfy.
     *
     * This option is intended for rules targeting
     * JSON arrays.
     *
     * Defaults to std::nullopt.
     *
     * @par Example
     * @code{.cpp}
     * rule.type = rix::ValidationType::Array;
     * rule.element_type = rix::ValidationType::String;
     * @endcode
     *
     * @note
     * This property describes an element-type constraint.
     * It is not a general recursive schema definition.
     *
     * @see type
     * @see ValidationType
     */
    std::optional<ValidationType> element_type;

    /**
     * @brief Collection of permitted JSON values.
     *
     * @details
     * Stores candidate values against which the
     * selected input may be validated.
     *
     * Each candidate is represented as Json, allowing
     * the collection to contain JSON-compatible values.
     *
     * Defaults to an empty collection.
     *
     * @par Example
     * @code{.cpp}
     * rule.allowed_values = {
     *     "pending",
     *     "approved",
     *     "rejected"
     * };
     * @endcode
     *
     * @note
     * The evaluator determines how membership comparisons
     * are performed and what an empty allowed-values
     * collection means.
     *
     * @see type
     */
    std::vector<Json> allowed_values;

    /**
     * @brief Optional application-defined validation callback.
     *
     * @details
     * Holds a callable that receives the selected JSON value
     * by const reference and returns a boolean result.
     *
     * Applications can use this callback to express
     * constraints not directly represented by the
     * predefined rule properties.
     *
     * Defaults to an empty std::function.
     *
     * @par Example
     * @code{.cpp}
     * rule.custom = [](const rix::Json &value)
     * {
     *   return value.is_string() &&
     *          !value.get<std::string>().empty();
     * };
     * @endcode
     *
     * @par Ownership
     * The rule owns the std::function object.
     * Objects captured by the callable follow the
     * capture semantics chosen by the application.
     *
     * @warning
     * Avoid retaining references to short-lived objects
     * in callbacks that may be evaluated later.
     *
     * @note
     * The evaluator determines callback invocation
     * order and how callback exceptions are handled.
     *
     * @see custom_message
     */
    std::function<bool(const Json &)> custom;

    /**
     * @brief Diagnostic message for custom validation failure.
     *
     * @details
     * Provides the message associated with the
     * custom validation constraint.
     *
     * Defaults to "custom validation failed".
     *
     * @par Example
     * @code{.cpp}
     * rule.custom_message =
     *     "value does not satisfy the required format";
     * @endcode
     *
     * @warning
     * Avoid including sensitive information in
     * diagnostics that may become client-visible.
     *
     * @see custom
     */
    std::string custom_message{"custom validation failed"};
  };

  /**
   * @brief Stores a reusable collection of validation rules.
   *
   * @details
   * ValidationRules maintains a sequence of ValidationRule
   * objects that can be applied to request data.
   *
   * Rules are registered through add() and exposed
   * through rules().
   *
   * @par Ownership
   * The collection owns its ValidationRule objects.
   *
   * Each rule stores its configured values and optional
   * custom callable.
   *
   * @par Ordering
   * Rules are stored in a std::vector in registration order.
   *
   * Evaluation order and failure-reporting behavior belong
   * to the validation implementation consuming the rules.
   *
   * @par Example
   * @code{.cpp}
   * rix::ValidationRules rules;
   *
   * rix::ValidationRule name;
   * name.source = rix::ValidationSource::Body;
   * name.name = "name";
   * name.type = rix::ValidationType::String;
   * name.required = true;
   * name.minimum_length = 1;
   * name.maximum_length = 100;
   *
   * rules.add(name);
   *
   * rix::ValidationRule age;
   * age.source = rix::ValidationSource::Body;
   * age.name = "age";
   * age.type = rix::ValidationType::Integer;
   * age.minimum_number = 0.0;
   * age.maximum_number = 150.0;
   *
   * rules.add(age);
   * @endcode
   *
   * @par Thread safety
   * The collection does not provide explicit synchronization.
   *
   * Applications must coordinate modifications when
   * the same collection is accessible concurrently.
   *
   * @see ValidationRule
   * @see add()
   * @see rules()
   */
  class ValidationRules final
  {
  public:
    /**
     * @brief Appends a validation rule to the collection.
     *
     * @details
     * Registers a new ValidationRule in this collection.
     *
     * The rule is accepted by value, allowing callers
     * to supply an existing rule or a temporary.
     *
     * The implementation determines the exact storage
     * operation and any registration-time validation.
     *
     * @param rule
     *   Validation rule to register.
     *
     * @return
     *   Reference to this ValidationRules instance.
     *
     * @par Example
     * @code{.cpp}
     * rix::ValidationRules rules;
     *
     * rix::ValidationRule rule;
     * rule.name = "email";
     * rule.type = rix::ValidationType::String;
     *
     * rules.add(rule);
     * @endcode
     *
     * @warning
     * Adding a rule may reallocate internal vector
     * storage and invalidate previously retained
     * references or iterators to individual rules.
     *
     * @see rules()
     */
    ValidationRules &add(ValidationRule rule);

    /**
     * @brief Returns the registered validation rules.
     *
     * @details
     * Provides read-only access to the collection's
     * internally stored rules.
     *
     * The returned reference does not copy the vector.
     *
     * @return
     *   Const reference to the registered rule collection.
     *
     * @par Lifetime
     * The reference remains valid while the owning
     * ValidationRules instance remains alive.
     *
     * References to individual vector elements may
     * be invalidated by subsequent additions.
     *
     * @par Example
     * @code{.cpp}
     * for (const auto &rule : rules.rules())
     * {
     *   // Inspect the configured rule.
     * }
     * @endcode
     *
     * @note
     * The returned reference must not outlive
     * the ValidationRules instance.
     *
     * @see add()
     */
    [[nodiscard]]
    const std::vector<ValidationRule> &rules() const noexcept
    {
      return rules_;
    }

  private:
    /**
     * @brief Owned collection of registered rules.
     *
     * @details
     * Stores ValidationRule objects in a std::vector.
     *
     * The collection is initially empty.
     */
    std::vector<ValidationRule> rules_;
  };

} // namespace rix

#endif // RIX_VALIDATION_RULES_HPP
