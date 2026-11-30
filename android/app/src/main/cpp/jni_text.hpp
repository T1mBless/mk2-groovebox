// Conversion exacta entre cadenas Java (UTF-16) y std::string en UTF-8 estandar.
//
// GetStringUTFChars/NewStringUTF usan "UTF-8 modificado" (pares sustitutos de 6 bytes, NUL como C0 80) y
// NewStringUTF no acepta los 4 bytes de un emoji. Aqui se pasa por UTF-16 (GetStringChars/NewString), de modo
// que los nombres de archivo reales (emoji, acentos...) llegan intactos al nucleo y vuelven intactos a Kotlin.
// Las secuencias UTF-8 invalidas se sustituyen por U+FFFD.
#pragma once

#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mk2jni {

inline void appendUtf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) {
        o += static_cast<char>(cp);
    } else if (cp < 0x800) {
        o += static_cast<char>(0xC0 | (cp >> 6));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18));
        o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

inline std::string utf16ToUtf8(const jchar* s, size_t n) {
    std::string o;
    o.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
                ++i;
            } else {
                c = 0xFFFD;
            }
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            c = 0xFFFD;
        }
        appendUtf8(o, c);
    }
    return o;
}

inline std::vector<jchar> utf8ToUtf16(const std::string& s) {
    std::vector<jchar> o;
    o.reserve(s.size());
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const uint32_t b = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (b < 0x80) {
            cp = b;
        } else if (b >= 0xC2 && b <= 0xF4) {
            const size_t need = b >= 0xF0 ? 3 : (b >= 0xE0 ? 2 : 1);
            if (i + need < n) {
                uint32_t v = b & (need == 3 ? 0x07 : (need == 2 ? 0x0F : 0x1F));
                bool ok = true;
                for (size_t k = 1; k <= need; ++k) {
                    const uint32_t cb = static_cast<unsigned char>(s[i + k]);
                    if ((cb & 0xC0) != 0x80) {
                        ok = false;
                        break;
                    }
                    v = (v << 6) | (cb & 0x3F);
                }
                const uint32_t minv = need == 3 ? 0x10000 : (need == 2 ? 0x800 : 0x80);
                if (ok && v >= minv && v <= 0x10FFFF && !(v >= 0xD800 && v <= 0xDFFF)) {
                    cp = v;
                    len = need + 1;
                }
            }
        }
        i += len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            o.push_back(static_cast<jchar>(0xD800 + (cp >> 10)));
            o.push_back(static_cast<jchar>(0xDC00 + (cp & 0x3FF)));
        } else {
            o.push_back(static_cast<jchar>(cp));
        }
    }
    return o;
}

inline std::string fromJava(JNIEnv* env, jstring s) {
    if (!s) return {};
    const jsize n = env->GetStringLength(s);
    const jchar* c = env->GetStringChars(s, nullptr);
    if (!c) return {};
    std::string r = utf16ToUtf8(c, static_cast<size_t>(n));
    env->ReleaseStringChars(s, c);
    return r;
}

// nullptr si la JVM no pudo crear la cadena (con excepcion pendiente: el llamador decide).
inline jstring toJava(JNIEnv* env, const std::string& s) {
    static const jchar kEmpty = 0;
    const std::vector<jchar> u = utf8ToUtf16(s);
    return env->NewString(u.empty() ? &kEmpty : u.data(), static_cast<jsize>(u.size()));
}

}  // namespace mk2jni
