#pragma once
// A dependency-free JSON value, parser and writer.
//
// Object keys keep INSERTION ORDER rather than being sorted or hashed. The
// account database is a JSON file that humans read and that backups diff, so a
// load/save round trip must not reshuffle it.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <variant>

namespace flix {

class Json {
public:
    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(const Json& other);
    Json(Json&&) noexcept = default;
    Json& operator=(Json other) noexcept {
        using std::swap;
        swap(type_, other.type_);
        swap(bool_, other.bool_);
        swap(scalar_, other.scalar_);
        swap(children_, other.children_);
        return *this;
    }
    Json(std::nullptr_t) {}
    Json(bool v) : type_(Type::Bool), bool_(v) {}
    Json(double v) : type_(Type::Number), scalar_(static_cast<double>(v)) {}
    Json(int v) : type_(Type::Number), scalar_(static_cast<double>(v)) {}
    Json(long long v) : type_(Type::Number), scalar_(static_cast<double>(v)) {}
    Json(std::uint64_t v) : type_(Type::Number), scalar_(static_cast<double>(v)) {}
    Json(const char* v) : type_(Type::String), scalar_(std::string(v)) {}
    Json(std::string v) : type_(Type::String), scalar_(std::move(v)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    // -- scalar access; each returns `fallback` on a type mismatch, so reading
    // a hand-edited or older database never throws, it degrades to defaults.
    bool asBool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    double asDouble(double fallback = 0) const { return type_ == Type::Number ? std::get<double>(scalar_) : fallback; }
    int asInt(int fallback = 0) const {
        return type_ == Type::Number ? static_cast<int>(std::get<double>(scalar_)) : fallback;
    }
    std::int64_t asInt64(std::int64_t fallback = 0) const {
        return type_ == Type::Number ? static_cast<std::int64_t>(std::get<double>(scalar_)) : fallback;
    }
    std::string asString(const std::string& fallback = {}) const {
        return type_ == Type::String ? stringRef() : fallback;
    }
    const std::string& stringRef() const {
        static const std::string empty;
        const auto* s = std::get_if<std::string>(&scalar_);
        return s ? *s : empty;
    }

    // -- arrays
    std::size_t size() const {
        if (type_ == Type::Array) return items().size();
        if (type_ == Type::Object) return keys().size();
        return 0;
    }
    Json& operator[](std::size_t i) { return items()[i]; }
    const Json& operator[](std::size_t i) const { return items()[i]; }
    void push(Json v) {
        if (type_ != Type::Array) { type_ = Type::Array; items().clear(); }
        items().push_back(std::move(v));
    }
    const std::vector<Json>& items() const { return children().array; }
    std::vector<Json>& items() { return mutableChildren().array; }

    // -- objects
    bool contains(const std::string& key) const { return members().count(key) != 0; }

    /// Read-only lookup. Returns a shared null value when absent, so chained
    /// reads like `db["users"]["bob"]["admin"].asBool()` are safe on a partial
    /// document instead of needing a guard at every level.
    const Json& operator[](const std::string& key) const {
        auto it = members().find(key);
        return it == members().end() ? nullValue() : it->second;
    }

    /// Inserting lookup. Creates the key (as null) when absent.
    Json& operator[](const std::string& key) {
        auto& data = mutableChildren();
        if (type_ != Type::Object) { type_ = Type::Object; data.fields.clear(); data.order.clear(); }
        auto it = data.fields.find(key);
        if (it == data.fields.end()) {
            data.order.push_back(key);
            it = data.fields.emplace(key, Json{}).first;
        }
        return it->second;
    }

    void set(const std::string& key, Json value) { (*this)[key] = std::move(value); }
    void erase(const std::string& key);

    /// Object keys in insertion order.
    const std::vector<std::string>& keys() const { return children().order; }
    /// Object members in KEY order, for a scan that reads every value and does
    /// not care which comes first: going through keys() costs a lookup each.
    const std::map<std::string, Json>& members() const { return children().fields; }

    // -- serialisation
    /// `indent` of 0 writes compact JSON with no whitespace.
    std::string dump(int indent = 0) const;

    /// Parses `text`. On failure returns false and fills `error`; `out` is
    /// left untouched, so a caller can keep whatever it already had.
    static bool parse(const std::string& text, Json& out, std::string& error);

    /// Consume a named top-level object's rows instead of retaining its tree.
    /// A null key begins a new table (last duplicate wins). Stage callback
    /// results until the entire document has parsed successfully.
    using RowSink = std::function<void(const std::string*, Json&)>;
    static bool parseWithRowSink(const std::string& text, Json& out, std::string& error,
                                 const char* table, const RowSink& sink);

    /// Convenience for callers with nothing to do about a parse failure.
    static Json parseOrNull(const std::string& text);

    static bool parseFile(const std::string& path, Json& out, std::string& error);
    bool writeFile(const std::string& path, int indent = 0) const;

private:
    static const Json& nullValue();
    void dumpTo(std::string& out, int indent, int depth) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    // Inventory counts dominate large saves. Scalars need no containers.
    // Owned children are deep-copied so background saves never alias live edits.
    struct Children {
        std::vector<Json> array;
        std::map<std::string, Json> fields;
        std::vector<std::string> order;
    };
    std::unique_ptr<Children> children_;
    // A count and a string cannot coexist. Keep numbers inline without
    // reserving a second string object for every saved inventory entry.
    std::variant<double, std::string> scalar_{0.0};
    const Children& children() const {
        static const Children empty;
        return children_ ? *children_ : empty;
    }
    Children& mutableChildren() {
        if (!children_) children_ = std::make_unique<Children>();
        return *children_;
    }
};

/// Escapes `in` as a JSON string body, including the surrounding quotes.
std::string jsonEscape(const std::string& in);

} // namespace flix
