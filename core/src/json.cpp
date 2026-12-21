/**
 * @file json.cpp
 * @brief Lector y escritor JSON.
 */
#include "vtvcore/json.h"
#include "vtvcore/util.h"

namespace vtv {

namespace {

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : s_(s) {}

    bool document(JsonValue& v)
    {
        ws();
        if (!value(v, 0)) return false;
        ws();
        return p_ == s_.size();
    }

private:
    void ws()
    {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_;
    }
    bool eat(char c)
    {
        if (p_ < s_.size() && s_[p_] == c) {
            ++p_;
            return true;
        }
        return false;
    }
    bool literal(std::string_view w)
    {
        if (s_.compare(p_, w.size(), w) != 0) return false;
        p_ += w.size();
        return true;
    }
    bool hex4(uint32_t& v)
    {
        if (p_ + 4 > s_.size()) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool string(std::string& out)
    {
        if (!eat('"')) return false;
        while (p_ < s_.size()) {
            const char c = s_[p_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (p_ >= s_.size()) return false;
            const char e = s_[p_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo = 0;
                    if (!literal("\\u") || !hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                util::appendUtf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool value(JsonValue& v, int depth)
    {
        if (depth > 32 || p_ >= s_.size()) return false;
        const char c = s_[p_];
        if (c == '"') {
            v.type = JsonValue::Type::String;
            return string(v.string);
        }
        if (c == '{') {
            ++p_;
            v.type = JsonValue::Type::Object;
            ws();
            if (eat('}')) return true;
            for (;;) {
                ws();
                std::string k;
                if (!string(k)) return false;
                ws();
                if (!eat(':')) return false;
                ws();
                v.items.emplace_back();
                if (!value(v.items.back(), depth + 1)) return false;
                v.keys.push_back(std::move(k));
                ws();
                if (eat(',')) continue;
                return eat('}');
            }
        }
        if (c == '[') {
            ++p_;
            v.type = JsonValue::Type::Array;
            ws();
            if (eat(']')) return true;
            for (;;) {
                ws();
                v.items.emplace_back();
                if (!value(v.items.back(), depth + 1)) return false;
                ws();
                if (eat(',')) continue;
                return eat(']');
            }
        }
        if (literal("true")) { v.type = JsonValue::Type::Bool; v.boolean = true; return true; }
        if (literal("false")) { v.type = JsonValue::Type::Bool; v.boolean = false; return true; }
        if (literal("null")) { v.type = JsonValue::Type::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t b = p_;
            while (p_ < s_.size() && (s_[p_] == '-' || s_[p_] == '+' || s_[p_] == '.' || s_[p_] == 'e' ||
                                      s_[p_] == 'E' || (s_[p_] >= '0' && s_[p_] <= '9')))
                ++p_;
            v.type = JsonValue::Type::Number;
            return util::parseDouble(s_.substr(b, p_ - b), v.number);
        }
        return false;
    }

    std::string_view s_;
    size_t p_ = 0;
};

} // namespace

// =============================================================================
// JsonValue
// =============================================================================
const JsonValue* JsonValue::get(std::string_view key) const
{
    if (type != Type::Object) return nullptr;
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == key) return &items[i];
    return nullptr;
}

std::string JsonValue::str(std::string_view key, const std::string& def) const
{
    const JsonValue* v = get(key);
    return (v && v->type == Type::String) ? v->string : def;
}

double JsonValue::num(std::string_view key, double def) const
{
    const JsonValue* v = get(key);
    return (v && v->type == Type::Number) ? v->number : def;
}

bool JsonValue::flag(std::string_view key, bool def) const
{
    const JsonValue* v = get(key);
    return (v && v->type == Type::Bool) ? v->boolean : def;
}

bool parseJson(std::string_view text, JsonValue& out)
{
    out = JsonValue();
    JsonParser p(text);
    return p.document(out);
}

bool parseJsonObject(std::string_view text, JsonObject& out)
{
    out.clear();
    JsonValue v;
    if (!parseJson(text, v) || !v.isObject()) return false;
    for (size_t i = 0; i < v.keys.size(); ++i) out[v.keys[i]] = v.items[i];
    return true;
}

std::string jsonString(const JsonObject& o, const std::string& key, const std::string& def)
{
    auto it = o.find(key);
    return (it != o.end() && it->second.type == JsonValue::Type::String) ? it->second.string : def;
}

double jsonNumber(const JsonObject& o, const std::string& key, double def)
{
    auto it = o.find(key);
    return (it != o.end() && it->second.type == JsonValue::Type::Number) ? it->second.number : def;
}

bool jsonBool(const JsonObject& o, const std::string& key, bool def)
{
    auto it = o.find(key);
    return (it != o.end() && it->second.type == JsonValue::Type::Bool) ? it->second.boolean : def;
}

// =============================================================================
// JsonWriter
// =============================================================================
void JsonWriter::separator()
{
    if (afterKey_) {
        afterKey_ = false;
        return;
    }
    if (!first_.empty()) {
        if (!first_.back()) out_ += ',';
        first_.back() = false;
    }
}

JsonWriter& JsonWriter::beginObject()
{
    separator();
    out_ += '{';
    first_.push_back(true);
    return *this;
}

JsonWriter& JsonWriter::endObject()
{
    out_ += '}';
    if (!first_.empty()) first_.pop_back();
    return *this;
}

JsonWriter& JsonWriter::beginArray()
{
    separator();
    out_ += '[';
    first_.push_back(true);
    return *this;
}

JsonWriter& JsonWriter::endArray()
{
    out_ += ']';
    if (!first_.empty()) first_.pop_back();
    return *this;
}

JsonWriter& JsonWriter::key(std::string_view k)
{
    separator();
    out_ += '"';
    out_ += util::jsonEscape(k);
    out_ += "\":";
    afterKey_ = true;
    return *this;
}

JsonWriter& JsonWriter::value(std::string_view v)
{
    separator();
    out_ += '"';
    out_ += util::jsonEscape(v);
    out_ += '"';
    return *this;
}

JsonWriter& JsonWriter::value(double v, int decimals)
{
    separator();
    out_ += util::formatDouble(v, decimals);
    return *this;
}

JsonWriter& JsonWriter::value(int v)
{
    separator();
    out_ += std::to_string(v);
    return *this;
}

JsonWriter& JsonWriter::value(long long v)
{
    separator();
    out_ += std::to_string(v);
    return *this;
}

JsonWriter& JsonWriter::value(bool v)
{
    separator();
    out_ += v ? "true" : "false";
    return *this;
}

JsonWriter& JsonWriter::null()
{
    separator();
    out_ += "null";
    return *this;
}

} // namespace vtv
