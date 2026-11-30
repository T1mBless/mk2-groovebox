// Cola lock-free de un productor y un consumidor (SPSC), capacidad fija potencia de 2.
// Ni reserva memoria tras el constructor ni usa locks: try_push/try_pop son seguros para
// el hilo de audio. Un solo hilo puede llamar a try_push y un solo hilo (otro) a try_pop.
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <utility>

namespace mk2 {

template <typename T, size_t Capacity>
class SpscQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "la capacidad debe ser potencia de 2");

public:
    SpscQueue() : buf_(new T[Capacity]) {}
    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    static constexpr size_t capacity() { return Capacity; }

    // Productor. Devuelve false si la cola está llena.
    bool try_push(T&& v) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        if (t - h == Capacity) return false;
        buf_[t & kMask] = std::move(v);
        tail_.store(t + 1, std::memory_order_release);  // publica el elemento
        return true;
    }
    bool try_push(const T& v) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        if (t - h == Capacity) return false;
        buf_[t & kMask] = v;
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }

    // Consumidor. Devuelve false si la cola está vacía. Mueve el elemento a `out`
    // (la celda queda en estado "movido", p. ej. un shared_ptr nulo).
    bool try_pop(T& out) {
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t t = tail_.load(std::memory_order_acquire);
        if (h == t) return false;
        out = std::move(buf_[h & kMask]);
        head_.store(h + 1, std::memory_order_release);  // libera la celda al productor
        return true;
    }

    // Aproximado (otro hilo puede estar modificando la cola).
    size_t size_approx() const {
        return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
    }

private:
    static constexpr size_t kMask = Capacity - 1;

    std::unique_ptr<T[]> buf_;
    // Contadores crecientes (se enmascaran al indexar). El relleno evita false sharing
    // entre el índice del productor y el del consumidor.
    char pad0_[64] = {};
    std::atomic<size_t> head_{0};  // escribe el consumidor
    char pad1_[64] = {};
    std::atomic<size_t> tail_{0};  // escribe el productor
    char pad2_[64] = {};
};

}  // namespace mk2
