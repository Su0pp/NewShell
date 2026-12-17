#pragma once

#include <optional>
#include <string>

// The launcher's calculator: arithmetic and unit conversions. It is a small parser of its own
// and never runs the text as code. Angles are in radians.
namespace calc {

struct Result {
    std::string expression;  // what was typed
    double value = 0;
    std::string text;  // the answer as it is shown and copied: "14", "3.10685596 mi"
};

// "2*(3+4)", "sqrt(16)", "200*10%", "2^10" or "5 km in mi"; nothing for any other text, and for
// a lone number or constant, which is not a calculation.
std::optional<Result> evaluate(const std::string& text);

// A number as a person reads it: up to `digits` significant digits, no trailing zeros.
std::string format(double value, int digits = 12);

}  // namespace calc
