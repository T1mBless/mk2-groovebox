// Anillo SPSC de frames estereo float intercalados (un productor y un consumidor), con la memoria
// reservada de antemano: write/read/discard no reservan ni toman locks, asi que el productor puede ser un
// hilo de tiempo real (callback de captura, Engine::process) y el consumidor otro hilo (grabador de
// samples) o el hilo de audio (monitor de entrada).
//
//   - reserve(): UNA vez, fuera de tiempo real y sin hilos activos (capacidad potencia de 2, en frames).
//   - write(): productor. Si no cabe todo, escribe lo que cabe y cuenta el resto en dropped().
//   - read() / discard(): consumidor.
//   - written() / readCount(): contadores monotonos de frames (posicion absoluta en el flujo). Un marcador
//     tomado con written() en el productor se compara con readCount() en el consumidor.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace mk2 {

class StereoRing {
public:
    StereoRing() = default;
    StereoRing(const StereoRing&) = delete;
    StereoRing& operator=(const StereoRing&) = delete;

    // Con la potencia de 2 inmediatamente superior o igual a `frames`. Sin hilos activos.
    void reserve(size_t frames) {
        size_t c = 2;
        while (c < frames) c <<= 1;
        buf_.reset(new float[c * 2]());
        cap_ = c;
        mask_ = c - 1;
        reset();
    }
    // Pone los contadores a cero. Sin hilos activos.
    void reset() {
        wr_.store(0, std::memory_order_relaxed);
        rd_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
    }
    size_t capacity() const { return cap_; }

    // Productor. `in` = frames intercalados de 1 o 2 canales (1 = se duplica); se multiplican por `gain`.
    // Devuelve los frames escritos.
    size_t write(const float* in, int channels, size_t frames, float gain = 1.0f) {
        if (!buf_ || frames == 0) return 0;
        const uint64_t w = wr_.load(std::memory_order_relaxed);
        const uint64_t r = rd_.load(std::memory_order_acquire);
        const size_t freeFrames = cap_ - static_cast<size_t>(w - r);
        const size_t n = frames < freeFrames ? frames : freeFrames;
        if (n < frames) dropped_.fetch_add(frames - n, std::memory_order_relaxed);
        float* b = buf_.get();
        if (channels >= 2) {
            for (size_t i = 0; i < n; ++i) {
                const size_t k = static_cast<size_t>((w + i) & mask_) * 2;
                b[k] = in[2 * i] * gain;
                b[k + 1] = in[2 * i + 1] * gain;
            }
        } else {
            for (size_t i = 0; i < n; ++i) {
                const size_t k = static_cast<size_t>((w + i) & mask_) * 2;
                const float v = in[i] * gain;
                b[k] = v;
                b[k + 1] = v;
            }
        }
        wr_.store(w + n, std::memory_order_release);
        return n;
    }

    // Consumidor. Copia hasta `maxFrames` frames estereo intercalados.
    size_t read(float* out, size_t maxFrames) {
        if (!buf_) return 0;
        const uint64_t r = rd_.load(std::memory_order_relaxed);
        const uint64_t w = wr_.load(std::memory_order_acquire);
        size_t n = static_cast<size_t>(w - r);
        if (n > maxFrames) n = maxFrames;
        const float* b = buf_.get();
        for (size_t i = 0; i < n; ++i) {
            const size_t k = static_cast<size_t>((r + i) & mask_) * 2;
            out[2 * i] = b[k];
            out[2 * i + 1] = b[k + 1];
        }
        rd_.store(r + n, std::memory_order_release);
        return n;
    }
    // Consumidor. Salta hasta `maxFrames` frames sin copiarlos; devuelve los saltados.
    size_t skip(size_t maxFrames) {
        const uint64_t r = rd_.load(std::memory_order_relaxed);
        const uint64_t w = wr_.load(std::memory_order_acquire);
        size_t n = static_cast<size_t>(w - r);
        if (n > maxFrames) n = maxFrames;
        rd_.store(r + n, std::memory_order_release);
        return n;
    }
    size_t discard() { return skip(~static_cast<size_t>(0)); }

    size_t available() const {
        return static_cast<size_t>(wr_.load(std::memory_order_acquire) - rd_.load(std::memory_order_acquire));
    }
    uint64_t written() const { return wr_.load(std::memory_order_acquire); }
    uint64_t readCount() const { return rd_.load(std::memory_order_acquire); }
    uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
    std::unique_ptr<float[]> buf_;
    size_t cap_ = 0, mask_ = 0;
    [[maybe_unused]] char pad0_[64] = {};
    std::atomic<uint64_t> wr_{0};
    [[maybe_unused]] char pad1_[64] = {};
    std::atomic<uint64_t> rd_{0};
    [[maybe_unused]] char pad2_[64] = {};
    std::atomic<uint64_t> dropped_{0};
};

}  // namespace mk2
