// Troceado de un flujo de bytes MIDI en mensajes completos. Función pura y portable
// (sin dependencias de Android) para poder probarla también en Windows.
//
// Reglas:
//  - Un paquete puede traer varios mensajes seguidos y/o running status.
//  - Bytes de tiempo real (>= F8) se entregan al instante como mensajes de 1 byte y no
//    alteran el mensaje en curso (pueden aparecer en medio de un SysEx o de un mensaje).
//  - SysEx: desde F0 hasta F7, aunque cruce varios paquetes. Si llega otro status
//    (no tiempo real) antes del F7, el SysEx se descarta.
//  - Los mensajes de sistema común (F1..F6) cancelan el running status; F4/F5 (no definidos)
//    se ignoran.
//  - Los bytes de datos sin status previo (basura al principio) se descartan.
//  - Un SysEx de más de kMaxSysexBytes se descarta.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mk2 {

// Longitud total (status + datos) de un mensaje corto según su status. 0 para status no
// válidos (< 0x80), F0/F7 (SysEx, longitud variable) y F4/F5 (indefinidos).
inline std::size_t midiMessageLength(std::uint8_t status) {
    if (status < 0x80) return 0;
    if (status < 0xF0) {
        const unsigned type = status & 0xF0u;
        return (type == 0xC0 || type == 0xD0) ? 2 : 3;
    }
    switch (status) {
        case 0xF1:
        case 0xF3: return 2;
        case 0xF2: return 3;
        case 0xF6: return 1;
        case 0xF0:
        case 0xF4:
        case 0xF5:
        case 0xF7: return 0;
        default: return 1;  // F8..FF tiempo real
    }
}

constexpr std::size_t kMaxSysexBytes = 1u << 16;

// Estado del troceador; conservarlo entre paquetes del mismo puerto.
struct MidiSplitState {
    std::uint8_t running = 0;  // running status (solo mensajes de canal)
    std::uint8_t status = 0;   // status del mensaje corto en curso (0 = ninguno)
    std::uint8_t data[2] = {0, 0};
    std::size_t have = 0;  // bytes de datos acumulados
    std::size_t need = 0;  // bytes de datos esperados
    bool inSysex = false;
    std::vector<std::uint8_t> sysex;

    void reset() {
        running = 0;
        status = 0;
        have = need = 0;
        inSysex = false;
        sysex.clear();
    }
};

// Procesa 'n' bytes y llama a emit(const uint8_t* msg, size_t len) por cada mensaje completo.
template <typename Emit>
void splitMidiStream(MidiSplitState& s, const std::uint8_t* d, std::size_t n, Emit&& emit) {
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t b = d[i];

        if (b >= 0xF8) {  // tiempo real: transparente
            emit(&b, std::size_t(1));
            continue;
        }

        if (b >= 0x80) {
            if (s.inSysex) {
                if (b == 0xF7) {
                    s.sysex.push_back(b);
                    emit(s.sysex.data(), s.sysex.size());
                    s.inSysex = false;
                    s.sysex.clear();
                    continue;
                }
                // Otro status sin F7: SysEx abortado.
                s.inSysex = false;
                s.sysex.clear();
            }
            s.status = 0;
            s.have = s.need = 0;
            if (b == 0xF0) {
                s.running = 0;
                s.inSysex = true;
                s.sysex.push_back(b);
            } else if (b == 0xF7 || b == 0xF4 || b == 0xF5) {
                s.running = 0;  // F7 suelto o indefinidos: se ignoran
            } else if (b == 0xF6) {
                s.running = 0;
                emit(&b, std::size_t(1));
            } else if (b < 0xF0) {
                s.running = b;
                s.status = b;
                s.need = midiMessageLength(b) - 1;
            } else {  // F1, F2, F3
                s.running = 0;
                s.status = b;
                s.need = midiMessageLength(b) - 1;
            }
            continue;
        }

        // Byte de datos.
        if (s.inSysex) {
            if (s.sysex.size() >= kMaxSysexBytes) {
                s.inSysex = false;
                s.sysex.clear();
            } else {
                s.sysex.push_back(b);
            }
            continue;
        }
        if (s.status == 0) {
            if (s.running == 0) continue;  // basura sin status
            s.status = s.running;          // running status: nuevo mensaje
            s.have = 0;
            s.need = midiMessageLength(s.running) - 1;
        }
        s.data[s.have++] = b;
        if (s.have == s.need) {
            const std::uint8_t msg[3] = {s.status, s.data[0], s.data[1]};
            emit(msg, s.need + 1);
            s.have = 0;
            s.status = 0;  // canal: el siguiente dato reabre con 'running'; sistema: running = 0
        }
    }
}

}  // namespace mk2
