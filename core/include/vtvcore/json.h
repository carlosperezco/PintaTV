/**
 * @file json.h
 * @brief Lector y escritor JSON mínimos (objetos, listas, textos, números, booleanos).
 */
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace vtv {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> items;    ///< Elementos de una lista, o valores de un objeto.
    std::vector<std::string> keys;   ///< Claves de un objeto (en paralelo con items).

    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    /// Miembro de un objeto (o nullptr).
    const JsonValue* get(std::string_view key) const;
    std::string str(std::string_view key, const std::string& def = {}) const;
    double num(std::string_view key, double def = 0.0) const;
    bool flag(std::string_view key, bool def = false) const;
};

/// Analiza un documento JSON completo (anidamiento máximo: 32).
bool parseJson(std::string_view text, JsonValue& out);

/// Compatibilidad: objeto de primer nivel como mapa clave → valor.
using JsonObject = std::map<std::string, JsonValue>;
bool parseJsonObject(std::string_view text, JsonObject& out);
std::string jsonString(const JsonObject& o, const std::string& key, const std::string& def = {});
double jsonNumber(const JsonObject& o, const std::string& key, double def = 0.0);
bool jsonBool(const JsonObject& o, const std::string& key, bool def = false);

/**
 * @brief Escritor JSON sencillo: gestiona comas y escapes.
 *
 *   JsonWriter w; w.beginObject(); w.key("a"); w.value(1); w.endObject(); w.str();
 */
class JsonWriter {
public:
    JsonWriter& beginObject();
    JsonWriter& endObject();
    JsonWriter& beginArray();
    JsonWriter& endArray();
    JsonWriter& key(std::string_view k);
    JsonWriter& value(std::string_view v);
    JsonWriter& value(const char* v) { return value(std::string_view(v)); }
    JsonWriter& value(const std::string& v) { return value(std::string_view(v)); }
    JsonWriter& value(double v, int decimals = 3);
    JsonWriter& value(int v);
    JsonWriter& value(long long v);
    JsonWriter& value(bool v);
    JsonWriter& null();
    const std::string& str() const { return out_; }

private:
    void separator();
    std::string out_;
    std::vector<bool> first_;   ///< ¿Primer elemento del contenedor actual?
    bool afterKey_ = false;
};

} // namespace vtv
