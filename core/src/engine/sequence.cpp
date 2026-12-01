#include "mk2/engine/sequence.hpp"

#include <algorithm>
#include <cstring>

namespace mk2 {

uint32_t Sequence::lowerBound(uint32_t tick) const {
    uint32_t lo = 0, hi = count_;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (ev_[mid].tick < tick) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int Sequence::insert(const SeqEvent& e) {
    if (count_ >= kMaxSeqEvents) return -1;
    // upper bound: tras los eventos con el mismo tick.
    uint32_t lo = 0, hi = count_;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (ev_[mid].tick <= e.tick) lo = mid + 1;
        else hi = mid;
    }
    if (lo < count_) std::memmove(&ev_[lo + 1], &ev_[lo], (count_ - lo) * sizeof(SeqEvent));
    ev_[lo] = e;
    ++count_;
    return static_cast<int>(lo);
}

void Sequence::removeAt(uint32_t i) {
    if (i >= count_) return;
    if (i + 1 < count_) std::memmove(&ev_[i], &ev_[i + 1], (count_ - i - 1) * sizeof(SeqEvent));
    --count_;
}

uint32_t Sequence::eraseRange(uint32_t tickFrom, uint32_t tickTo, int slot) {
    uint32_t w = 0;
    for (uint32_t r = 0; r < count_; ++r) {
        const SeqEvent& e = ev_[r];
        const bool kill = e.tick >= tickFrom && e.tick < tickTo && (slot < 0 || e.slot == slot);
        if (!kill) {
            if (w != r) ev_[w] = e;
            ++w;
        }
    }
    const uint32_t removed = count_ - w;
    count_ = w;
    return removed;
}

uint32_t Sequence::eraseSlot(int slot) { return eraseRange(0, 0xFFFFFFFFu, slot); }

void Sequence::copyFrom(const Sequence& o) {
    if (&o == this) return;
    count_ = o.count_;
    if (count_) std::memcpy(ev_, o.ev_, count_ * sizeof(SeqEvent));
}

uint32_t Sequence::copyTo(SeqEvent* dst, uint32_t capacity) const {
    const uint32_t n = std::min(count_, capacity);
    if (n && dst) std::memcpy(dst, ev_, n * sizeof(SeqEvent));
    return n;
}

uint32_t Sequence::copyRangeTo(SeqEvent* dst, uint32_t capacity, uint32_t from, uint32_t to) const {
    if (!dst || from >= to) return 0;
    const uint32_t lo = lowerBound(from), hi = lowerBound(to);
    const uint32_t n = std::min(hi - lo, capacity);
    if (n) std::memcpy(dst, ev_ + lo, n * sizeof(SeqEvent));
    return n;
}

uint32_t Sequence::assign(const SeqEvent* src, uint32_t n) {
    count_ = 0;
    if (!src) return 0;
    n = std::min(n, kMaxSeqEvents);
    bool sorted = true;
    for (uint32_t i = 0; i < n; ++i) {
        ev_[i] = src[i];
        if (i > 0 && ev_[i].tick < ev_[i - 1].tick) sorted = false;
    }
    count_ = n;
    if (!sorted)
        std::stable_sort(ev_, ev_ + n,
                         [](const SeqEvent& a, const SeqEvent& b) { return a.tick < b.tick; });
    return count_;
}

}  // namespace mk2
