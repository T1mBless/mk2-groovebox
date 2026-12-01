// Modelo del secuenciador: eventos, rejillas y la secuencia (capacidad fija, sin reservas).
//   - PPQ = 960, compás 4/4 (3840 ticks por compás).
//   - Una sola pista de batería: cada evento dispara un slot del Sampler.
//   - La secuencia es un array ordenado por tick (estable: a igual tick, orden de inserción).
//     Insertar/borrar desplaza memoria (memmove); con 8192 eventos máx. cuesta microsegundos.
//   - Nada aquí reserva memoria tras construir: es seguro usarlo en el hilo de audio.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mk2 {

constexpr uint32_t kPpq = 960;
constexpr uint32_t kBeatsPerBar = 4;
constexpr uint32_t kTicksPerBar = kPpq * kBeatsPerBar;  // 3840
constexpr uint32_t kMaxSeqEvents = 8192;

constexpr int kMinLengthBars = 1;
constexpr int kMaxLengthBars = 32;  // longitudes validas: 1, 2, 4, 8, 16 y 32 compases
constexpr int kSequenceCount = 16;  // secuencias del Engine (memoria preasignada para todas)
constexpr int kMaxSongSteps = 64;   // pasos de la song
constexpr int kMaxSongReps = 16;    // repeticiones por paso
constexpr int kDefaultLengthBars = 2;
constexpr double kMinTempo = 30.0;
constexpr double kMaxTempo = 300.0;
constexpr double kDefaultTempo = 90.0;

// 20 bytes (sin relleno extra): tick 4 + durTicks 4 + pass 4 + slot 2 + vel 1 + tune 1 + cutoff 1 +
// length 1 + 2 de relleno final.
struct SeqEvent {
    uint32_t tick = 0;      // posición dentro del loop, 0 <= tick < longitud del loop
    uint32_t durTicks = 0;  // 0 = sin noteOff (la muestra suena entera)
    uint32_t pass = 0;      // pasada de grabación (evita redisparar en la misma pasada)
    uint16_t slot = 0;      // slot del Sampler (0..127)
    uint8_t vel = 100;      // 1..127
    int8_t tune = 0;        // modificador por golpe: semitonos -48..+48 (0 = sin cambio)
    uint8_t cutoff = 0;     // 0 = el del pad; 1..255 = corte absoluto, log de 40 Hz a 18 kHz
    uint8_t length = 0;     // 0 = completo; 1..255 = fracción de la duración del sample (+ release 10 ms)
};
static_assert(sizeof(SeqEvent) == 20, "SeqEvent debe seguir midiendo 20 bytes");

// El orden coincide con los LEDs de rejilla del MK2: 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T.
// "T" = tresillo (la negra en tresillo son 3 notas en 2 tiempos = 640 ticks).
enum class Grid : uint8_t { Q4, Q4T, Q8, Q8T, Q16, Q16T, Q32, Q32T };
constexpr int kGridCount = 8;

constexpr uint32_t gridTicks(Grid g) {
    switch (g) {
        case Grid::Q4: return 960;
        case Grid::Q4T: return 640;
        case Grid::Q8: return 480;
        case Grid::Q8T: return 320;
        case Grid::Q16: return 240;
        case Grid::Q16T: return 160;
        case Grid::Q32: return 120;
        case Grid::Q32T: return 80;
    }
    return 240;
}

class Sequence {
public:
    Sequence() = default;

    uint32_t size() const { return count_; }
    bool empty() const { return count_ == 0; }
    bool full() const { return count_ >= kMaxSeqEvents; }
    const SeqEvent& operator[](uint32_t i) const { return ev_[i]; }
    SeqEvent& at(uint32_t i) { return ev_[i]; }
    const SeqEvent* data() const { return ev_; }

    // Primer índice con tick >= `tick` (size() si no hay).
    uint32_t lowerBound(uint32_t tick) const;

    // Inserta tras los eventos con el mismo tick. Devuelve el índice, o -1 si está llena
    // (el evento se descarta y la secuencia no cambia).
    int insert(const SeqEvent& e);

    void removeAt(uint32_t i);

    // Borra los eventos con tickFrom <= tick < tickTo (y del slot dado; slot < 0 = cualquiera).
    // Devuelve cuántos borró.
    uint32_t eraseRange(uint32_t tickFrom, uint32_t tickTo, int slot = -1);
    uint32_t eraseSlot(int slot);
    void clear() { count_ = 0; }

    // Copias sin reservar (solo mueven los `size()` eventos usados).
    void copyFrom(const Sequence& o);
    uint32_t copyTo(SeqEvent* dst, uint32_t capacity) const;  // devuelve cuántos copió
    // Copia los eventos con from <= tick < to (la secuencia está ordenada: un tramo contiguo).
    uint32_t copyRangeTo(SeqEvent* dst, uint32_t capacity, uint32_t from, uint32_t to) const;
    // Sustituye el contenido; ordena (estable) si hace falta y descarta lo que exceda la capacidad.
    // Devuelve cuántos eventos quedaron.
    uint32_t assign(const SeqEvent* src, uint32_t n);

private:
    uint32_t count_ = 0;
    SeqEvent ev_[kMaxSeqEvents];
};

}  // namespace mk2
