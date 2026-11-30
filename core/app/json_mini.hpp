// JSON minimo propio (sin dependencias): escritor en streaming y parser en arbol.
//   - Soporta objetos, arrays, strings con escapes (\uXXXX con pares sustitutos), numeros, bool y null.
//   - El parser es robusto ante entradas maliciosas: nunca lanza ni se sale de rango, con limites de tamano,
//     profundidad, nodos y longitud de string (ver Limits). Los numeros siguen la gramatica JSON estricta.
//   - Independiente de la configuracion regional (el punto decimal siempre es '.').
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mk2::app::json {

struct Limits {
    size_t maxBytes = 32u * 1024u * 1024u;  // tamano del texto
    int maxDepth = 32;                      // anidamiento de objetos/arrays
    size_t maxNodes = 1u << 18;             // valores en total
    size_t maxString = 1u << 20;            // bytes por string o clave
};

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> items;         // Array: elementos; Object: valores (paralelo a keys)
    std::vector<std::string> keys;    // Object

    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    bool isString() const { return type == Type::String; }
    bool isNumber() const { return type == Type::Number; }
    bool isBool() const { return type == Type::Bool; }
    // Primer miembro con esa clave (nullptr si no es objeto o no existe).
    const Value* get(const std::string& key) const;
};

// Devuelve false y rellena `err` (con posicion) si el texto no es JSON valido o supera los limites.
bool parse(const char* text, size_t size, Value& out, std::string& err, const Limits& limits = Limits());
inline bool parse(const std::string& text, Value& out, std::string& err, const Limits& limits = Limits()) {
    return parse(text.data(), text.size(), out, err, limits);
}

// Numero -> texto JSON sin perdida y en la forma mas corta (enteros sin decimales; NaN/Inf -> 0).
std::string formatDouble(double v);
std::string formatFloat(float v);  // la forma mas corta que vuelve a dar el mismo float

class Writer {
public:
    explicit Writer(bool pretty = false) : pretty_(pretty) {}
    Writer& beginObject();
    Writer& endObject();
    Writer& beginArray();
    Writer& endArray();
    Writer& key(const std::string& k);  // dentro de un objeto, antes de su valor
    Writer& str(const std::string& v);
    Writer& num(double v);
    Writer& numF(float v);  // float en su forma mas corta
    Writer& integer(long long v);
    Writer& boolean(bool v);
    Writer& null();
    // Atajos clave + valor
    Writer& kv(const char* k, const std::string& v) { return key(k).str(v); }
    Writer& kv(const char* k, const char* v) { return key(k).str(v); }
    Writer& kvNum(const char* k, double v) { return key(k).num(v); }
    Writer& kvF(const char* k, float v) { return key(k).numF(v); }
    Writer& kvInt(const char* k, long long v) { return key(k).integer(v); }
    Writer& kvBool(const char* k, bool v) { return key(k).boolean(v); }
    const std::string& text() const { return out_; }
    std::string take() { return std::move(out_); }

private:
    void sep();
    void newline();
    void putString(const std::string& v);
    struct Level {
        bool object;
        bool any;
    };
    std::vector<Level> stack_;
    std::string out_;
    bool pretty_;
    bool afterKey_ = false;
};

}  // namespace mk2::app::json
