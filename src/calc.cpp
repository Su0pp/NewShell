#include "calc.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <vector>

namespace calc {

namespace {

struct Token {
    enum class Kind { Number, Operator, Name } kind;
    double number = 0;
    std::string text;  // the operator or the lower-case name
};

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

std::string trim(const std::string& text) {
    std::size_t start = 0, end = text.size();
    while (start < end && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(start, end - start);
}

bool startsWith(const std::string& text, std::size_t at, const char* prefix) {
    return text.compare(at, std::char_traits<char>::length(prefix), prefix) == 0;
}

// Text to tokens; false for anything that is not arithmetic.
bool tokenize(const std::string& source, std::vector<Token>& out) {
    std::size_t i = 0;
    while (i < source.size()) {
        const unsigned char c = static_cast<unsigned char>(source[i]);
        if (std::isspace(c)) {
            ++i;
        } else if (std::isdigit(c) || c == '.') {
            char* end = nullptr;
            const double value = std::strtod(source.c_str() + i, &end);
            if (end == source.c_str() + i) return false;
            // strtod would also take "inf", "nan" and hex; only plain decimals are numbers.
            for (const char* p = source.c_str() + i; p < end; ++p) {
                if (!std::isdigit(static_cast<unsigned char>(*p)) && *p != '.' && *p != 'e' && *p != 'E' &&
                    *p != '+' && *p != '-')
                    return false;
            }
            out.push_back({Token::Kind::Number, value, {}});
            i = static_cast<std::size_t>(end - source.c_str());
        } else if (c == '*' && i + 1 < source.size() && source[i + 1] == '*') {
            out.push_back({Token::Kind::Operator, 0, "^"});
            i += 2;
        } else if (std::string("+-*/%^(),").find(static_cast<char>(c)) != std::string::npos) {
            out.push_back({Token::Kind::Operator, 0, std::string(1, static_cast<char>(c))});
            ++i;
        } else if (startsWith(source, i, "×") || startsWith(source, i, "·")) {  // × ·
            out.push_back({Token::Kind::Operator, 0, "*"});
            i += 2;
        } else if (startsWith(source, i, "÷")) {  // ÷
            out.push_back({Token::Kind::Operator, 0, "/"});
            i += 2;
        } else if (c == 'x' || c == 'X') {
            // "2x3" is a product; a name that starts with x is not one we know anyway.
            if (i + 1 < source.size() && std::isalpha(static_cast<unsigned char>(source[i + 1]))) return false;
            out.push_back({Token::Kind::Operator, 0, "*"});
            ++i;
        } else if (std::isalpha(c)) {
            std::size_t end = i;
            while (end < source.size() && std::isalnum(static_cast<unsigned char>(source[end]))) ++end;
            out.push_back({Token::Kind::Name, 0, lower(source.substr(i, end - i))});
            i = end;
        } else {
            return false;
        }
    }
    return true;
}

const std::map<std::string, double>& constants() {
    static const std::map<std::string, double> table = {{"pi", M_PI}, {"e", M_E}, {"tau", 2 * M_PI}};
    return table;
}

using Function = std::function<double(const std::vector<double>&)>;

const std::map<std::string, Function>& functions() {
    static const auto one = [](double (*f)(double)) {
        return Function([f](const std::vector<double>& a) { return a.size() == 1 ? f(a[0]) : std::nan(""); });
    };
    static const auto two = [](double (*f)(double, double)) {
        return Function([f](const std::vector<double>& a) { return a.size() == 2 ? f(a[0], a[1]) : std::nan(""); });
    };
    static const std::map<std::string, Function> table = {
        {"sqrt", one(std::sqrt)}, {"cbrt", one(std::cbrt)}, {"abs", one(std::fabs)},
        {"sin", one(std::sin)},   {"cos", one(std::cos)},   {"tan", one(std::tan)},
        {"asin", one(std::asin)}, {"acos", one(std::acos)}, {"atan", one(std::atan)},
        {"ln", one(std::log)},    {"log", one(std::log10)}, {"log2", one(std::log2)},
        {"exp", one(std::exp)},   {"floor", one(std::floor)}, {"ceil", one(std::ceil)},
        // JavaScript's Math.round: halves go up.
        {"round", Function([](const std::vector<double>& a) {
             return a.size() == 1 ? std::floor(a[0] + 0.5) : std::nan("");
         })},
        {"pow", two(std::pow)},
        {"min", Function([](const std::vector<double>& a) {
             return a.empty() ? std::nan("") : *std::ranges::min_element(a);
         })},
        {"max", Function([](const std::vector<double>& a) {
             return a.empty() ? std::nan("") : *std::ranges::max_element(a);
         })},
    };
    return table;
}

// A recursive descent parser over the tokens.
class Parser {
public:
    explicit Parser(const std::vector<Token>& tokens) : tokens_(tokens) {}

    // The value, or nothing if the tokens are not one complete expression.
    std::optional<double> run(bool plain) {
        const double value = expression();
        if (failed_ || position_ != tokens_.size() || (!plain && !sawOperation_) || !std::isfinite(value))
            return std::nullopt;
        return value;
    }

private:
    const Token* peek(std::size_t ahead = 0) const {
        return position_ + ahead < tokens_.size() ? &tokens_[position_ + ahead] : nullptr;
    }
    static bool is(const Token* token, const char* op) {
        return token && token->kind == Token::Kind::Operator && token->text == op;
    }
    static bool startsOperand(const Token* token) {
        return token && (token->kind != Token::Kind::Operator || token->text == "(");
    }
    double fail() {
        failed_ = true;
        return 0;
    }

    double expression() {
        double value = term();
        while (!failed_ && (is(peek(), "+") || is(peek(), "-"))) {
            const bool plus = tokens_[position_++].text == "+";
            const double right = term();
            value = plus ? value + right : value - right;
            sawOperation_ = true;
        }
        return value;
    }

    double term() {
        double value = unary();
        while (!failed_ && (is(peek(), "*") || is(peek(), "/") || is(peek(), "%"))) {
            const std::string op = tokens_[position_++].text;
            const double right = unary();
            value = op == "*" ? value * right : op == "/" ? value / right : std::fmod(value, right);
            sawOperation_ = true;
        }
        return value;
    }

    double unary() {
        if (is(peek(), "-")) {
            ++position_;
            sawOperation_ = true;
            return -unary();
        }
        if (is(peek(), "+")) {
            ++position_;
            return unary();
        }
        return power();
    }

    // 2^3^2 is 2^(3^2); -2^2 is -(2^2).
    double power() {
        const double base = postfix();
        if (!failed_ && is(peek(), "^")) {
            ++position_;
            sawOperation_ = true;
            return std::pow(base, unary());
        }
        return base;
    }

    // 50% is 0.5, while 7 % 3 is a remainder: a % with no operand after it is a percentage.
    double postfix() {
        double value = primary();
        while (!failed_ && is(peek(), "%") && !startsOperand(peek(1))) {
            ++position_;
            sawOperation_ = true;
            value /= 100;
        }
        return value;
    }

    double primary() {
        const Token* token = peek();
        if (!token) return fail();
        if (token->kind == Token::Kind::Number) {
            ++position_;
            return token->number;
        }
        if (is(token, "(")) {
            ++position_;
            sawOperation_ = true;
            const double value = expression();
            if (!is(peek(), ")")) return fail();
            ++position_;
            return value;
        }
        if (token->kind == Token::Kind::Name) {
            ++position_;
            if (const auto constant = constants().find(token->text);
                constant != constants().end() && !is(peek(), "("))
                return constant->second;
            const auto function = functions().find(token->text);
            if (function == functions().end() || !is(peek(), "(")) return fail();
            ++position_;
            sawOperation_ = true;
            std::vector<double> arguments;
            if (!is(peek(), ")")) {
                arguments.push_back(expression());
                while (!failed_ && is(peek(), ",")) {
                    ++position_;
                    arguments.push_back(expression());
                }
            }
            if (failed_ || !is(peek(), ")")) return fail();
            ++position_;
            return function->second(arguments);
        }
        return fail();
    }

    const std::vector<Token>& tokens_;
    std::size_t position_ = 0;
    bool sawOperation_ = false;
    bool failed_ = false;
};

std::optional<Result> math(const std::string& source, bool plain) {
    const std::string text = trim(source);
    if (text.empty()) return std::nullopt;
    std::vector<Token> tokens;
    if (!tokenize(text, tokens) || tokens.empty()) return std::nullopt;
    const std::optional<double> value = Parser(tokens).run(plain);
    if (!value) return std::nullopt;
    return Result{text, *value, format(*value)};
}

// ---- Units ----------------------------------------------------------------------

struct Unit {
    std::string category;
    double factor;  // in the category's base unit; for temperatures 0 = C, 1 = F, 2 = K
    std::string symbol;
};

const std::map<std::string, Unit>& units() {
    static const std::map<std::string, Unit> table = [] {
        std::map<std::string, Unit> u;
        const auto add = [&u](const char* category, double factor, const char* symbol,
                              std::initializer_list<const char*> names) {
            for (const char* name : names) u[name] = {category, factor, symbol};
        };
        // length, base metre
        add("length", 1, "m", {"m", "meter", "metre"});
        add("length", 1000, "km", {"km", "kilometer", "kilometre"});
        add("length", 0.01, "cm", {"cm", "centimeter", "centimetre"});
        add("length", 0.001, "mm", {"mm", "millimeter", "millimetre"});
        add("length", 1609.344, "mi", {"mi", "mile"});
        add("length", 0.3048, "ft", {"ft", "foot", "feet"});
        add("length", 0.0254, "in", {"in", "inch", "inches"});
        add("length", 0.9144, "yd", {"yd", "yard"});
        add("length", 1852, "nmi", {"nmi", "nauticalmile"});
        // mass, base kilogram
        add("mass", 1, "kg", {"kg", "kilogram", "kilo"});
        add("mass", 0.001, "g", {"g", "gram"});
        add("mass", 0.000001, "mg", {"mg", "milligram"});
        add("mass", 1000, "t", {"t", "tonne"});
        add("mass", 0.45359237, "lb", {"lb", "lbs", "pound"});
        add("mass", 0.028349523125, "oz", {"oz", "ounce"});
        add("mass", 6.35029318, "st", {"st", "stone"});
        // volume, base litre (US measures)
        add("volume", 1, "L", {"l", "liter", "litre"});
        add("volume", 0.001, "ml", {"ml", "milliliter", "millilitre"});
        add("volume", 0.01, "cl", {"cl", "centiliter"});
        add("volume", 0.1, "dl", {"dl", "deciliter"});
        add("volume", 3.785411784, "gal", {"gal", "gallon"});
        add("volume", 0.946352946, "qt", {"qt", "quart"});
        add("volume", 0.473176473, "pt", {"pt", "pint"});
        add("volume", 0.2365882365, "cup", {"cup"});
        add("volume", 0.0295735295625, "fl oz", {"floz", "fluidounce"});
        add("volume", 0.01478676478125, "tbsp", {"tbsp", "tablespoon"});
        add("volume", 0.00492892159375, "tsp", {"tsp", "teaspoon"});
        // speed, base m/s
        add("speed", 1, "m/s", {"m/s", "mps"});
        add("speed", 1 / 3.6, "km/h", {"km/h", "kmh", "kph"});
        add("speed", 0.44704, "mph", {"mph"});
        add("speed", 0.514444444, "kn", {"kn", "knot", "kt"});
        add("speed", 0.3048, "ft/s", {"ft/s", "fps"});
        // area, base square metre
        add("area", 1, "m²", {"m2", "sqm"});
        add("area", 1000000, "km²", {"km2", "sqkm"});
        add("area", 10000, "ha", {"ha", "hectare"});
        add("area", 4046.8564224, "acre", {"acre"});
        add("area", 0.09290304, "ft²", {"ft2", "sqft"});
        add("area", 0.00064516, "in²", {"in2", "sqin"});
        add("area", 2589988.110336, "mi²", {"mi2", "sqmi"});
        // data, base byte (kB = 1000 B, KiB = 1024 B)
        add("data", 1, "B", {"b", "byte"});
        add("data", 1000, "kB", {"kb", "kilobyte"});
        add("data", 1e6, "MB", {"mb", "megabyte"});
        add("data", 1e9, "GB", {"gb", "gigabyte"});
        add("data", 1e12, "TB", {"tb", "terabyte"});
        add("data", 1024, "KiB", {"kib", "kibibyte"});
        add("data", 1048576, "MiB", {"mib", "mebibyte"});
        add("data", 1073741824, "GiB", {"gib", "gibibyte"});
        add("data", 1099511627776.0, "TiB", {"tib", "tebibyte"});
        add("data", 0.125, "bit", {"bit"});
        add("data", 125, "kbit", {"kbit", "kilobit"});
        add("data", 125000, "Mbit", {"mbit", "megabit"});
        add("data", 125000000, "Gbit", {"gbit", "gigabit"});
        // time, base second
        add("time", 1, "s", {"s", "sec", "second"});
        add("time", 0.001, "ms", {"ms", "millisecond"});
        add("time", 60, "min", {"min", "minute"});
        add("time", 3600, "h", {"h", "hr", "hour"});
        add("time", 86400, "d", {"d", "day"});
        add("time", 604800, "wk", {"wk", "week"});
        add("time", 31557600, "yr", {"y", "yr", "year"});
        // temperature: not a plain factor, handled apart
        add("temp", 0, "°C", {"c", "celsius", "centigrade"});
        add("temp", 1, "°F", {"f", "fahrenheit"});
        add("temp", 2, "K", {"k", "kelvin"});
        return u;
    }();
    return table;
}

// Replaces every occurrence of `from` in `text`.
std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
    return text;
}

const Unit* findUnit(const std::string& raw) {
    std::string name;
    for (const char c : lower(raw)) {
        if (!std::isspace(static_cast<unsigned char>(c))) name += c;
    }
    name = replaced(replaced(replaced(replaced(name, "²", "2"), "³", "3"), "°", ""), "º", "");
    if (name.empty()) return nullptr;
    const auto find = [](const std::string& key) -> const Unit* {
        const auto hit = units().find(key);
        return hit == units().end() ? nullptr : &hit->second;
    };
    if (const Unit* unit = find(name)) return unit;
    // A plural: miles, kilometers, inches.
    if (name.size() > 2 && name.ends_with("es")) {
        if (const Unit* unit = find(name.substr(0, name.size() - 2))) return unit;
    }
    if (name.size() > 1 && name.ends_with("s")) {
        if (const Unit* unit = find(name.substr(0, name.size() - 1))) return unit;
    }
    return nullptr;
}

double toCelsius(double value, int kind) {
    return kind == 0 ? value : kind == 1 ? (value - 32) * 5 / 9 : value - 273.15;
}

double fromCelsius(double celsius, int kind) {
    return kind == 0 ? celsius : kind == 1 ? celsius * 9 / 5 + 32 : celsius + 273.15;
}

// "5 km in mi", "100 f to c", "2*3 kg to lb".
std::optional<Result> convert(const std::string& source) {
    const std::string text = trim(source);
    // The last "in", "to", "into", "as" or "->" that has a unit of one or two words after it.
    static const std::vector<std::string> words = {" into ", " in ", " to ", " as ", " -> "};
    const std::string folded = lower(text);
    std::size_t split = std::string::npos, length = 0;
    for (const std::string& word : words) {
        for (std::size_t at = folded.find(word); at != std::string::npos; at = folded.find(word, at + 1)) {
            const std::string right = trim(text.substr(at + word.size()));
            const bool unitLike = !right.empty() && std::ranges::count(right, ' ') <= 1;
            if (at > 0 && unitLike && (split == std::string::npos || at > split)) {
                split = at;
                length = word.size();
            }
        }
    }
    if (split == std::string::npos) return std::nullopt;
    const std::string leftText = trim(text.substr(0, split));
    const std::string rightText = trim(text.substr(split + length));

    // The left side: an amount (maybe a sum like 2*3) that ends in a digit, a dot or a bracket,
    // then the unit's name; the shortest amount that leaves a unit-looking rest.
    std::string amountText, unitText;
    for (std::size_t i = 1; i < leftText.size() && unitText.empty(); ++i) {
        const unsigned char before = static_cast<unsigned char>(leftText[i - 1]);
        if (!std::isdigit(before) && before != '.' && before != ')') continue;
        const std::string rest = trim(leftText.substr(i));
        if (rest.empty()) continue;
        const unsigned char first = static_cast<unsigned char>(rest[0]);
        if (!std::isalpha(first) && first < 0x80) continue;
        const bool plainName = std::ranges::all_of(rest, [](char c) {
            const unsigned char u = static_cast<unsigned char>(c);
            return std::isalnum(u) || u == '/' || u == ' ' || u >= 0x80;
        });
        if (!plainName) continue;
        amountText = trim(leftText.substr(0, i));
        unitText = rest;
    }
    if (amountText.empty() || unitText.empty()) return std::nullopt;
    const Unit* from = findUnit(unitText);
    const Unit* to = findUnit(rightText);
    if (!from || !to || from->category != to->category) return std::nullopt;
    const std::optional<Result> amount = math(amountText, true);
    if (!amount) return std::nullopt;
    double value;
    if (from->category == "temp") {
        value = fromCelsius(toCelsius(amount->value, static_cast<int>(from->factor)), static_cast<int>(to->factor));
    } else {
        value = amount->value * from->factor / to->factor;
    }
    if (!std::isfinite(value)) return std::nullopt;
    return Result{text, value, format(value, 8) + " " + to->symbol};
}

}  // namespace

std::string format(double value, int digits) {
    if (value == 0) return "0";
    const double magnitude = std::fabs(value);
    char buffer[64];
    if (magnitude >= 1e15 || magnitude < 1e-6) {
        std::snprintf(buffer, sizeof buffer, "%.6e", value);
        std::string text = buffer;  // 1.500000e+20 -> 1.5e20
        const std::size_t e = text.find('e');
        std::string mantissa = text.substr(0, e);
        int exponent = std::atoi(text.c_str() + e + 1);
        if (mantissa.find('.') != std::string::npos) {
            while (mantissa.back() == '0') mantissa.pop_back();
            if (mantissa.back() == '.') mantissa.pop_back();
        }
        return mantissa + "e" + (exponent < 0 ? "-" : "") + std::to_string(std::abs(exponent));
    }
    std::snprintf(buffer, sizeof buffer, "%.*g", digits, value);
    std::string text = buffer;
    // %g may still use an exponent for large numbers; spell those out.
    if (text.find('e') != std::string::npos) {
        std::snprintf(buffer, sizeof buffer, "%.0f", value);
        text = buffer;
    }
    return text;
}

std::optional<Result> evaluate(const std::string& text) {
    if (std::optional<Result> converted = convert(text)) return converted;
    return math(text, false);
}

}  // namespace calc
