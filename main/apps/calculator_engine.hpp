#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace qubit {
class CalculatorEngine {
public:
    const std::string &value() const { return entry_; }
    const char *error() const { return error_; }
    char operation() const { return operation_; }
    std::string left() const { return format(accumulator_); }

    void restore(const std::string &value) {
        if (value.empty() || value.size() > 19 ||
            value.find_first_not_of("-+.0123456789eE") != std::string::npos) return;
        char *end = nullptr;
        const double number = std::strtod(value.c_str(), &end);
        if (end == value.c_str() + value.size() && std::isfinite(number)) entry_ = value;
    }

    void digit(char key) {
        if (key < '0' || key > '9') return;
        beginEntry();
        if (entry_ == "0" || entry_ == "-0") entry_.back() = key;
        else if (digits() < 12) entry_ += key;
    }

    void decimal() {
        beginEntry();
        if (entry_.find_first_of(".eE") == std::string::npos) entry_ += '.';
    }

    void erase() {
        if (replace_ || error_ || entry_.find_first_of("eE") != std::string::npos) return;
        entry_.pop_back();
        if (entry_.empty() || entry_ == "-") entry_ = "0";
    }

    void negate() {
        if (error_ || (replace_ && operation_) || entry_ == "0") beginEntry();
        if (entry_.starts_with('-')) entry_.erase(0, 1);
        else entry_.insert(0, 1, '-');
    }

    void clear() { *this = CalculatorEngine{}; }

    void select(char operation) {
        if (error_ || !operation || !std::strchr("+-x/", operation)) return;
        if (operation_ && !replace_ && !apply()) return;
        accumulator_ = number();
        operation_ = operation;
        replace_ = true;
    }

    void equals() {
        if (!operation_ || replace_ || error_) return;
        if (apply()) {
            operation_ = 0;
            replace_ = true;
        }
    }

private:
    static std::string format(double value) {
        if (value == 0) return "0";
        char text[32]{};
        std::snprintf(text, sizeof(text), "%.12g", value);
        return text;
    }

    int digits() const {
        return std::count_if(entry_.begin(), entry_.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
    }

    double number() const { return std::strtod(entry_.c_str(), nullptr); }

    void beginEntry() {
        if (error_) clear();
        if (!replace_) return;
        entry_ = "0";
        replace_ = false;
    }

    bool apply() {
        const double right = number();
        double result = accumulator_;
        switch (operation_) {
        case '+': result += right; break;
        case '-': result -= right; break;
        case 'x': result *= right; break;
        case '/':
            if (right == 0) return fail("Деление на ноль");
            result /= right;
            break;
        default: break;
        }
        if (!std::isfinite(result)) return fail("Вне диапазона");
        entry_ = format(result);
        return true;
    }

    bool fail(const char *error) {
        error_ = error;
        operation_ = 0;
        replace_ = true;
        return false;
    }

    std::string entry_ = "0";
    double accumulator_{};
    char operation_{};
    const char *error_{};
    bool replace_ = true;
};
} // namespace qubit
