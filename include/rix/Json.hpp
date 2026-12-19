#if !defined(RIX_JSON_HPP)
#define RIX_JSON_HPP

/**
 * @file Json.hpp
 * @brief JSON value integration and object construction utilities for Rix.
 *
 * @details
 * Provides a lightweight interface for constructing JSON objects
 * using the nlohmann::json library.
 *
 * JSON (JavaScript Object Notation) is a structured data format
 * commonly used to exchange information between HTTP clients
 * and servers.
 *
 * This header provides:
 * - Json: An alias for nlohmann::json.
 * - json(): A factory function for creating an empty JSON object.
 * - json(key, value, ...): A variadic factory function for
 *   constructing JSON objects from key-value pairs.
 *
 * The variadic factory uses C++ perfect forwarding to preserve
 * the value categories of the supplied arguments.
 *
 * @par Design
 * Rix does not introduce a separate JSON value representation.
 * Json directly exposes the underlying nlohmann::json type.
 *
 * Object creation, value conversion, storage, and serialization
 * therefore follow the behavior of the underlying library.
 *
 * @par Example
 * @code{.cpp}
 * #include <rix/Json.hpp>
 *
 * rix::Json data = rix::json(
 *     "name", "Rix",
 *     "version", 1,
 *     "enabled", true
 * );
 *
 * // Serialize the object to JSON text.
 * std::string output = data.dump();
 * @endcode
 *
 * @note
 * These utilities construct in-memory JSON objects.
 * They do not parse JSON text or perform application-level
 * schema validation.
 *
 * @see Json
 * @see json()
 */

#include <nlohmann/json.hpp>

#include <string>
#include <utility>

namespace rix
{
  /**
   * @brief JSON value type used by Rix.
   *
   * @details
   * Json is a type alias for nlohmann::json.
   *
   * It represents JSON values, including:
   * - Objects containing named members.
   * - Arrays containing ordered values.
   * - Strings.
   * - Numbers.
   * - Boolean values.
   * - Null values.
   *
   * Because Json is an alias rather than a wrapper,
   * the complete public interface of nlohmann::json
   * remains available.
   *
   * @par Example
   * @code{.cpp}
   * rix::Json object = rix::Json::object();
   * object["name"] = "Rix";
   *
   * rix::Json array = rix::Json::array();
   * array.push_back(10);
   * array.push_back(20);
   *
   * std::string text = object.dump();
   * @endcode
   *
   * @note
   * The behavior and exception guarantees of Json are
   * those provided by nlohmann::json.
   */
  using Json = nlohmann::json;

  /**
   * @brief Creates an empty JSON object.
   *
   * @details
   * Constructs and returns a JSON value whose type
   * is object and which initially contains no members.
   *
   * This is equivalent to calling Json::object().
   *
   * An empty JSON object is distinct from a JSON null
   * value and from an empty JSON array.
   *
   * @return
   *   An empty JSON object.
   *
   * @par Example
   * @code{.cpp}
   * rix::Json data = rix::json();
   *
   * data["name"] = "Rix";
   * data["version"] = 1;
   *
   * // data represents:
   * // {"name":"Rix","version":1}
   * @endcode
   *
   * @see Json
   */
  inline Json json()
  {
    return Json::object();
  }

  namespace detail
  {
    /**
     * @brief Appends key-value pairs to an existing JSON object.
     *
     * @details
     * Internal helper used by the variadic json() factory.
     *
     * The function converts the supplied key to std::string
     * and assigns the forwarded value to the corresponding
     * member of the JSON object.
     *
     * Remaining arguments are processed recursively until
     * all supplied key-value pairs have been assigned.
     *
     * If a key already exists, assignment replaces its
     * previously stored value.
     *
     * @tparam Key
     *   Type of the current key argument.
     *
     * @tparam Value
     *   Type of the current value argument.
     *
     * @tparam Rest
     *   Types of the remaining key-value arguments.
     *
     * @param result
     *   JSON object to which members are assigned.
     *
     * @param key
     *   Object member name, constructible as std::string.
     *
     * @param value
     *   Value to assign to the specified member.
     *   The value must be supported by nlohmann::json.
     *
     * @param rest
     *   Remaining arguments, arranged as alternating
     *   keys and values.
     *
     * @par Exception safety
     * String construction, JSON conversion, allocation,
     * and assignment may throw exceptions.
     *
     * The function does not provide rollback of earlier
     * assignments when processing a later pair fails.
     *
     * @note
     * This helper is an implementation detail and is
     * not intended as a public application interface.
     *
     * @see rix::json()
     */
    template <class Key, class Value, class... Rest>
    void append_json(
        Json &result,
        Key &&key,
        Value &&value,
        Rest &&...rest)
    {
      result[std::string(std::forward<Key>(key))] =
          std::forward<Value>(value);

      if constexpr (sizeof...(Rest) != 0)
        append_json(result, std::forward<Rest>(rest)...);
    }
  }

  /**
   * @brief Constructs a JSON object from key-value pairs.
   *
   * @details
   * Creates a new JSON object and inserts the supplied
   * arguments as alternating keys and values.
   *
   * Each key identifies an object member, while the
   * immediately following argument supplies its value.
   *
   * The number of arguments must be even.
   * At least one key-value pair is required by this
   * overload.
   *
   * Keys are converted to std::string before insertion.
   * Values are forwarded to the underlying JSON library.
   *
   * @tparam Key
   *   Type of the first key argument.
   *
   * @tparam Value
   *   Type of the first value argument.
   *
   * @tparam Rest
   *   Types of the remaining key-value arguments.
   *
   * @param key
   *   Name of the first object member.
   *
   * @param value
   *   Value associated with the first key.
   *
   * @param rest
   *   Zero or more additional key-value pairs.
   *
   * @return
   *   A new Json object containing the supplied members.
   *
   * @par Compile-time constraints
   * A static assertion requires the remaining argument
   * count to be even.
   *
   * This ensures that arguments form complete key-value
   * pairs.
   *
   * Key types must support construction of std::string,
   * and value types must support conversion or assignment
   * to nlohmann::json.
   *
   * @par Duplicate keys
   * If the same key appears multiple times, the later
   * assignment replaces the earlier value.
   *
   * @par Exception safety
   * Allocation, key construction, or JSON value conversion
   * may throw exceptions.
   *
   * The function does not suppress or translate exceptions
   * produced by the underlying operations.
   *
   * @par Example: Basic object
   * @code{.cpp}
   * rix::Json user = rix::json(
   *     "id", 42,
   *     "name", "Alice",
   *     "active", true
   * );
   * @endcode
   *
   * @par Example: Nested object
   * @code{.cpp}
   * rix::Json response = rix::json(
   *     "success", true,
   *     "data", rix::json(
   *         "id", 42,
   *         "name", "Alice"
   *     )
   * );
   * @endcode
   *
   * @par Example: Duplicate keys
   * @code{.cpp}
   * rix::Json data = rix::json(
   *     "status", "pending",
   *     "status", "completed"
   * );
   *
   * // data["status"] contains "completed".
   * @endcode
   *
   * @note
   * The factory constructs an object. It does not
   * validate the resulting data against a JSON schema.
   *
   * @see Json
   * @see detail::append_json()
   */
  template <class Key, class Value, class... Rest>
  Json json(
      Key &&key,
      Value &&value,
      Rest &&...rest)
  {
    static_assert(
        sizeof...(Rest) % 2 == 0,
        "JSON object arguments must be key/value pairs");

    Json result = Json::object();

    detail::append_json(
        result,
        std::forward<Key>(key),
        std::forward<Value>(value),
        std::forward<Rest>(rest)...);

    return result;
  }

} // namespace rix

#endif // RIX_JSON_HPP
