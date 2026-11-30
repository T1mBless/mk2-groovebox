#include "json_mini.hpp"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mk2::app::json {

const Value* Value::get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == key) return &items[i];
    return nullptr;
}

namespace {

char decimalPoint() {
    const std::lconv* lc = std::localeconv();
    return lc && lc->decimal_point && lc->decimal_point[0] ? lc->decimal_point[0] : '.';
}

// Pasa el texto formateado por la configuracion regional a punto decimal.
std::string fixPoint(std::string s) {
    const char dp = decimalPoint();
    if (dp != '.')
        for (char& c : s)
            if (c == dp) c = '.';
    return s;
}

class Parser {
public:
    Parser(const char* t, size_t n, const Limits& l) : t_(t), n_(n), lim_(l) {}

    bool run(Value& out, std::string& err) {
        if (n_ > lim_.maxBytes) {
            err = "JSON demasiado grande";
            return false;
        }
        // BOM UTF-8
        if (n_ >= 3 && static_cast<unsigned char>(t_[0]) == 0xEF && static_cast<unsigned char>(t_[1]) == 0xBB &&
            static_cast<unsigned char>(t_[2]) == 0xBF)
            i_ = 3;
        ws();
        if (!value(out, 0)) {
            err = err_ + " (posicion " + std::to_string(i_) + ")";
            return false;
        }
        ws();
        if (i_ != n_) {
            err = "texto sobrante tras el valor (posicion " + std::to_string(i_) + ")";
            return false;
        }
        return true;
    }

private:
    bool fail(const char* m) {
        if (err_.empty()) err_ = m;
        return false;
    }
    void ws() {
        while (i_ < n_ && (t_[i_] == ' ' || t_[i_] == '\t' || t_[i_] == '\n' || t_[i_] == '\r')) ++i_;
    }
    bool lit(const char* w) {
        const size_t l = std::strlen(w);
        if (n_ - i_ < l || std::memcmp(t_ + i_, w, l) != 0) return fail("literal no valido");
        i_ += l;
        return true;
    }

    bool value(Value& v, int depth) {
        if (++nodes_ > lim_.maxNodes) return fail("demasiados valores");
        if (i_ >= n_) return fail("fin inesperado");
        const char c = t_[i_];
        switch (c) {
            case '{': return object(v, depth);
            case '[': return array(v, depth);
            case '"':
                v.type = Value::Type::String;
                return string(v.s);
            case 't':
                v.type = Value::Type::Bool;
                v.b = true;
                return lit("true");
            case 'f':
                v.type = Value::Type::Bool;
                v.b = false;
                return lit("false");
            case 'n':
                v.type = Value::Type::Null;
                return lit("null");
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return number(v);
                return fail("caracter inesperado");
        }
    }

    bool object(Value& v, int depth) {
        if (depth + 1 > lim_.maxDepth) return fail("anidamiento excesivo");
        v.type = Value::Type::Object;
        ++i_;
        ws();
        if (i_ < n_ && t_[i_] == '}') {
            ++i_;
            return true;
        }
        for (;;) {
            ws();
            if (i_ >= n_ || t_[i_] != '"') return fail("se esperaba una clave");
            std::string k;
            if (!string(k)) return false;
            ws();
            if (i_ >= n_ || t_[i_] != ':') return fail("se esperaba ':'");
            ++i_;
            ws();
            v.keys.push_back(std::move(k));
            v.items.emplace_back();
            if (!value(v.items.back(), depth + 1)) return false;
            ws();
            if (i_ >= n_) return fail("fin inesperado");
            if (t_[i_] == ',') {
                ++i_;
                continue;
            }
            if (t_[i_] == '}') {
                ++i_;
                return true;
            }
            return fail("se esperaba ',' o '}'");
        }
    }

    bool array(Value& v, int depth) {
        if (depth + 1 > lim_.maxDepth) return fail("anidamiento excesivo");
        v.type = Value::Type::Array;
        ++i_;
        ws();
        if (i_ < n_ && t_[i_] == ']') {
            ++i_;
            return true;
        }
        for (;;) {
            ws();
            v.items.emplace_back();
            if (!value(v.items.back(), depth + 1)) return false;
            ws();
            if (i_ >= n_) return fail("fin inesperado");
            if (t_[i_] == ',') {
                ++i_;
                continue;
            }
            if (t_[i_] == ']') {
                ++i_;
                return true;
            }
            return fail("se esperaba ',' o ']'");
        }
    }

    bool hex4(unsigned& out) {
        if (n_ - i_ < 4) return fail("escape \\u incompleto");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = t_[i_ + static_cast<size_t>(k)];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return fail("escape \\u no valido");
        }
        i_ += 4;
        out = v;
        return true;
    }

    static void putUtf8(std::string& s, unsigned cp) {
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool string(std::string& out) {
        ++i_;  // comilla de apertura
        out.clear();
        for (;;) {
            if (i_ >= n_) return fail("string sin cerrar");
            const unsigned char c = static_cast<unsigned char>(t_[i_++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("caracter de control en un string");
            if (out.size() >= lim_.maxString) return fail("string demasiado largo");
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (i_ >= n_) return fail("escape incompleto");
            const char e = t_[i_++];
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
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {  // par sustituto
                        unsigned lo = 0;
                        if (n_ - i_ >= 6 && t_[i_] == '\\' && t_[i_ + 1] == 'u') {
                            const size_t save = i_;
                            i_ += 2;
                            if (!hex4(lo)) return false;
                            if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            else {
                                i_ = save;
                                cp = 0xFFFD;
                            }
                        } else {
                            cp = 0xFFFD;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    putUtf8(out, cp);
                    break;
                }
                default: return fail("escape no valido");
            }
        }
    }

    bool number(Value& v) {
        const size_t start = i_;
        auto digits = [&]() {
            const size_t s = i_;
            while (i_ < n_ && t_[i_] >= '0' && t_[i_] <= '9') ++i_;
            return i_ > s;
        };
        if (t_[i_] == '-') ++i_;
        if (i_ >= n_) return fail("numero incompleto");
        if (t_[i_] == '0') {
            ++i_;
        } else if (!digits()) {
            return fail("numero no valido");
        }
        if (i_ < n_ && t_[i_] == '.') {
            ++i_;
            if (!digits()) return fail("numero no valido");
        }
        if (i_ < n_ && (t_[i_] == 'e' || t_[i_] == 'E')) {
            ++i_;
            if (i_ < n_ && (t_[i_] == '+' || t_[i_] == '-')) ++i_;
            if (!digits()) return fail("numero no valido");
        }
        const size_t len = i_ - start;
        if (len > 64) return fail("numero demasiado largo");
        char buf[72];
        std::memcpy(buf, t_ + start, len);
        buf[len] = 0;
        const char dp = decimalPoint();
        if (dp != '.')
            for (size_t k = 0; k < len; ++k)
                if (buf[k] == '.') buf[k] = dp;
        const double d = std::strtod(buf, nullptr);
        if (!std::isfinite(d)) return fail("numero fuera de rango");
        v.type = Value::Type::Number;
        v.n = d;
        return true;
    }

    const char* t_;
    size_t n_;
    size_t i_ = 0;
    size_t nodes_ = 0;
    Limits lim_;
    std::string err_;
};

}  // namespace

bool parse(const char* text, size_t size, Value& out, std::string& err, const Limits& limits) {
    out = Value();
    err.clear();
    if (!text && size > 0) {
        err = "entrada nula";
        return false;
    }
    Parser p(text, size, limits);
    if (!p.run(out, err)) {
        out = Value();
        return false;
    }
    return true;
}

std::string formatDouble(double v) {
    if (!std::isfinite(v)) return "0";
    if (v == std::floor(v) && std::fabs(v) < 1e15) {
        char b[32];
        std::snprintf(b, sizeof b, "%.0f", v);
        return fixPoint(b) == "-0" ? "0" : fixPoint(b);
    }
    char b[40];
    for (int p = 15; p <= 17; ++p) {
        std::snprintf(b, sizeof b, "%.*g", p, v);
        if (std::strtod(b, nullptr) == v) break;
    }
    return fixPoint(b);
}

std::string formatFloat(float v) {
    if (!std::isfinite(v)) return "0";
    char b[40];
    for (int p = 6; p <= 9; ++p) {
        std::snprintf(b, sizeof b, "%.*g", p, static_cast<double>(v));
        if (std::strtof(b, nullptr) == v) break;
    }
    std::string s = fixPoint(b);
    return s == "-0" ? "0" : s;
}

// ---------------------------------------------------------------------------
void Writer::newline() {
    if (!pretty_) return;
    out_ += '\n';
    out_.append(stack_.size() * 2, ' ');
}

void Writer::sep() {
    if (afterKey_) {
        afterKey_ = false;
        return;
    }
    if (stack_.empty()) return;
    if (stack_.back().any) out_ += ',';
    stack_.back().any = true;
    newline();
}

void Writer::putString(const std::string& v) {
    out_ += '"';
    for (const unsigned char c : v) {
        switch (c) {
            case '"': out_ += "\\\""; break;
            case '\\': out_ += "\\\\"; break;
            case '\n': out_ += "\\n"; break;
            case '\r': out_ += "\\r"; break;
            case '\t': out_ += "\\t"; break;
            case '\b': out_ += "\\b"; break;
            case '\f': out_ += "\\f"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(c));
                    out_ += b;
                } else {
                    out_ += static_cast<char>(c);
                }
        }
    }
    out_ += '"';
}

Writer& Writer::beginObject() {
    sep();
    out_ += '{';
    stack_.push_back({true, false});
    return *this;
}
Writer& Writer::endObject() {
    const bool any = !stack_.empty() && stack_.back().any;
    if (!stack_.empty()) stack_.pop_back();
    if (any) newline();
    out_ += '}';
    return *this;
}
Writer& Writer::beginArray() {
    sep();
    out_ += '[';
    stack_.push_back({false, false});
    return *this;
}
Writer& Writer::endArray() {
    const bool any = !stack_.empty() && stack_.back().any;
    if (!stack_.empty()) stack_.pop_back();
    if (any) newline();
    out_ += ']';
    return *this;
}
Writer& Writer::key(const std::string& k) {
    sep();
    putString(k);
    out_ += pretty_ ? ": " : ":";
    afterKey_ = true;
    return *this;
}
Writer& Writer::str(const std::string& v) {
    sep();
    putString(v);
    return *this;
}
Writer& Writer::num(double v) {
    sep();
    out_ += formatDouble(v);
    return *this;
}
Writer& Writer::numF(float v) {
    sep();
    out_ += formatFloat(v);
    return *this;
}
Writer& Writer::integer(long long v) {
    sep();
    out_ += std::to_string(v);
    return *this;
}
Writer& Writer::boolean(bool v) {
    sep();
    out_ += v ? "true" : "false";
    return *this;
}
Writer& Writer::null() {
    sep();
    out_ += "null";
    return *this;
}

}  // namespace mk2::app::json
