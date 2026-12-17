#pragma once

#include <rix/Json.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rix
{
  enum class ValidationSource { Body, Query, Param };
  enum class ValidationType { Any, String, Integer, Number, Boolean, Object, Array };

  struct ValidationRule
  {
    ValidationSource source{ValidationSource::Body};
    std::string name; // Top-level key or JSON Pointer beginning with / for body rules.
    ValidationType type{ValidationType::Any};
    bool required{true};
    std::optional<std::size_t> minimum_length;
    std::optional<std::size_t> maximum_length;
    std::optional<double> minimum_number;
    std::optional<double> maximum_number;
    std::optional<ValidationType> element_type; // For arrays; checks every element.
    std::vector<Json> allowed_values;
    std::function<bool(const Json &)> custom;
    std::string custom_message{"custom validation failed"};
  };

  class ValidationRules final
  {
  public:
    ValidationRules &add(ValidationRule rule);
    [[nodiscard]] const std::vector<ValidationRule> &rules() const noexcept { return rules_; }

  private:
    std::vector<ValidationRule> rules_;
  };
}
