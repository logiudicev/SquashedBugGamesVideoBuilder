// Reading JSON with error messages that name the exact key that is wrong,
// for example: cuts[0].clips[2].duration_frames must be a whole number of at least 1.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <stdexcept>
#include <string>

namespace tbr::json {

using Json = nlohmann::json;

/// Thrown for a value that is missing or unusable. what() is ready to show.
struct ReadError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// A JSON value together with where it sits in the document.
class Node {
public:
    Node(const Json& value, std::string path) : value_(&value), path_(std::move(path)) {}

    [[nodiscard]] const std::string& path() const { return path_; }
    [[nodiscard]] const Json& raw() const { return *value_; }
    [[noreturn]] void fail(const std::string& what) const { throw ReadError((path_.empty() ? "the document" : path_) + " " + what); }

    void requireObject() const {
        if (!value_->is_object()) fail("must be an object");
    }

    [[nodiscard]] bool has(const char* key) const {
        const auto it = value_->find(key);
        return it != value_->end() && !it->is_null();
    }

    /// The member `key`, which must exist.
    [[nodiscard]] Node at(const char* key) const {
        requireObject();
        if (!has(key)) Node(*value_, child(key)).fail("is missing");
        return Node((*value_)[key], child(key));
    }

    [[nodiscard]] std::string string(const char* key) const {
        const Node node = at(key);
        if (!node.value_->is_string()) node.fail("must be text");
        return node.value_->get<std::string>();
    }
    [[nodiscard]] std::string string(const char* key, const std::string& fallback) const {
        return has(key) ? string(key) : fallback;
    }

    [[nodiscard]] std::int64_t integer(const char* key, std::int64_t minimum, std::int64_t maximum) const {
        const Node node = at(key);
        if (!node.value_->is_number_integer()) node.fail("must be a whole number");
        const auto value = node.value_->get<std::int64_t>();
        if (value < minimum || value > maximum) {
            node.fail("must be between " + std::to_string(minimum) + " and " + std::to_string(maximum));
        }
        return value;
    }
    [[nodiscard]] std::int64_t integer(const char* key, std::int64_t minimum, std::int64_t maximum,
                                       std::int64_t fallback) const {
        return has(key) ? integer(key, minimum, maximum) : fallback;
    }

    /// A number brought into range instead of refused: for values older
    /// versions could save out of range.
    [[nodiscard]] double clamped(const char* key, double minimum, double maximum, double fallback) const {
        if (!has(key)) return fallback;
        const double value = number(key, -1e12, 1e12);
        return value < minimum ? minimum : value > maximum ? maximum : value;
    }

    [[nodiscard]] double number(const char* key, double minimum, double maximum) const {
        const Node node = at(key);
        if (!node.value_->is_number()) node.fail("must be a number");
        const double value = node.value_->get<double>();
        if (!(value >= minimum && value <= maximum)) {
            node.fail("must be between " + trimmed(minimum) + " and " + trimmed(maximum));
        }
        return value;
    }
    [[nodiscard]] double number(const char* key, double minimum, double maximum, double fallback) const {
        return has(key) ? number(key, minimum, maximum) : fallback;
    }

    [[nodiscard]] bool boolean(const char* key, bool fallback) const {
        if (!has(key)) return fallback;
        const Node node = at(key);
        if (!node.value_->is_boolean()) node.fail("must be true or false");
        return node.value_->get<bool>();
    }

    /// Calls `each(Node)` for every element of the array `key`. A missing key is an empty list.
    template <typename Function>
    void each(const char* key, Function&& function) const {
        requireObject();
        if (!has(key)) return;
        const Json& array = (*value_)[key];
        if (!array.is_array()) Node(array, child(key)).fail("must be a list");
        std::size_t index = 0;
        for (const Json& item : array) function(Node(item, child(key) + "[" + std::to_string(index++) + "]"));
    }

    /// Calls `each(name, Node)` for every member of the object `key`. A missing key is empty.
    template <typename Function>
    void members(const char* key, Function&& function) const {
        requireObject();
        if (!has(key)) return;
        const Json& object = (*value_)[key];
        if (!object.is_object()) Node(object, child(key)).fail("must be an object");
        for (auto it = object.begin(); it != object.end(); ++it) {
            function(it.key(), Node(it.value(), child(key) + "." + it.key()));
        }
    }

private:
    [[nodiscard]] std::string child(const char* key) const { return path_.empty() ? key : path_ + "." + key; }
    static std::string trimmed(double value) {
        std::string text = std::to_string(value);
        text.erase(text.find_last_not_of('0') + 1);
        if (!text.empty() && text.back() == '.') text.pop_back();
        return text;
    }

    const Json* value_;
    std::string path_;
};

}  // namespace tbr::json
