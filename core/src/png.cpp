#include "mk2/png.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>

namespace mk2 {

namespace {

using Bytes = std::vector<std::uint8_t>;

const std::array<std::uint32_t, 256>& crcTable() {
    static const std::array<std::uint32_t, 256> t = [] {
        std::array<std::uint32_t, 256> r{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            r[n] = c;
        }
        return r;
    }();
    return t;
}

std::uint32_t crc32(const std::uint8_t* d, std::size_t n) {
    const auto& t = crcTable();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = t[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::uint32_t adler32(const Bytes& d) {
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t v : d) {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

void putBe32(Bytes& o, std::uint32_t v) {
    o.push_back(static_cast<std::uint8_t>(v >> 24));
    o.push_back(static_cast<std::uint8_t>(v >> 16));
    o.push_back(static_cast<std::uint8_t>(v >> 8));
    o.push_back(static_cast<std::uint8_t>(v));
}

void putChunk(Bytes& o, const char type[4], const Bytes& data) {
    putBe32(o, static_cast<std::uint32_t>(data.size()));
    Bytes td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    o.insert(o.end(), td.begin(), td.end());
    putBe32(o, crc32(td.data(), td.size()));
}

// ---------------------------------------------------------------------------
// zlib stored
// ---------------------------------------------------------------------------
Bytes zlibStored(const Bytes& raw) {
    Bytes z;
    z.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
    z.push_back(0x78);
    z.push_back(0x01);
    std::size_t pos = 0;
    do {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);  // BFINAL, BTYPE=00
        z.push_back(static_cast<std::uint8_t>(n & 0xFF));
        z.push_back(static_cast<std::uint8_t>((n >> 8) & 0xFF));
        z.push_back(static_cast<std::uint8_t>(~n & 0xFF));
        z.push_back(static_cast<std::uint8_t>((~n >> 8) & 0xFF));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    } while (pos < raw.size());
    putBe32(z, adler32(raw));
    return z;
}

// ---------------------------------------------------------------------------
// Deflate con Huffman fijo (RFC 1951, BTYPE=01)
// ---------------------------------------------------------------------------
constexpr int kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                              31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr int kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                               33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                               1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

class BitWriter {
public:
    explicit BitWriter(Bytes& out) : out_(out) {}
    // Bits LSB-first.
    void put(std::uint32_t v, int bits) {
        acc_ |= v << n_;
        n_ += bits;
        while (n_ >= 8) {
            out_.push_back(static_cast<std::uint8_t>(acc_ & 0xFF));
            acc_ >>= 8;
            n_ -= 8;
        }
    }
    // Código Huffman: se empaqueta desde el bit más significativo, es decir, invertido.
    void putCode(std::uint32_t code, int len) {
        std::uint32_t rev = 0;
        for (int i = 0; i < len; ++i) rev |= ((code >> i) & 1u) << (len - 1 - i);
        put(rev, len);
    }
    void flush() {
        if (n_ > 0) {
            out_.push_back(static_cast<std::uint8_t>(acc_ & 0xFF));
            acc_ = 0;
            n_ = 0;
        }
    }

private:
    Bytes& out_;
    std::uint32_t acc_ = 0;
    int n_ = 0;
};

void putLitLen(BitWriter& bw, int sym) {
    if (sym < 144) bw.putCode(static_cast<std::uint32_t>(0x30 + sym), 8);
    else if (sym < 256) bw.putCode(static_cast<std::uint32_t>(0x190 + sym - 144), 9);
    else if (sym < 280) bw.putCode(static_cast<std::uint32_t>(sym - 256), 7);
    else bw.putCode(static_cast<std::uint32_t>(0xC0 + sym - 280), 8);
}

void putMatch(BitWriter& bw, int len, int dist) {
    int li = 28;
    while (kLenBase[li] > len) --li;
    putLitLen(bw, 257 + li);
    if (kLenExtra[li]) bw.put(static_cast<std::uint32_t>(len - kLenBase[li]), kLenExtra[li]);
    int di = 29;
    while (kDistBase[di] > dist) --di;
    bw.putCode(static_cast<std::uint32_t>(di), 5);
    if (kDistExtra[di]) bw.put(static_cast<std::uint32_t>(dist - kDistBase[di]), kDistExtra[di]);
}

class Matcher {
public:
    static constexpr int kWindow = 32768;
    static constexpr int kMaxChain = 128;
    static constexpr int kMaxLen = 258;

    Matcher(const std::uint8_t* d, std::size_t n) : d_(d), n_(n), head_(65536, -1), prev_(n, -1) {}

    void insert(std::size_t p) {
        if (p + 2 >= n_) return;
        const std::uint32_t h = hash(p);
        prev_[p] = head_[h];
        head_[h] = static_cast<std::int32_t>(p);
    }

    // Mejor coincidencia en p con posiciones anteriores ya insertadas.
    void find(std::size_t p, int& bestLen, int& bestDist) const {
        bestLen = 0;
        bestDist = 0;
        if (p + 2 >= n_) return;
        const std::size_t maxLen = std::min<std::size_t>(kMaxLen, n_ - p);
        std::int32_t cand = head_[hash(p)];
        for (int chain = 0; chain < kMaxChain && cand >= 0; ++chain) {
            const std::size_t c = static_cast<std::size_t>(cand);
            if (p - c > static_cast<std::size_t>(kWindow)) break;
            if (d_[c + static_cast<std::size_t>(bestLen)] == d_[p + static_cast<std::size_t>(bestLen)] || bestLen == 0) {
                std::size_t l = 0;
                while (l < maxLen && d_[c + l] == d_[p + l]) ++l;
                if (static_cast<int>(l) > bestLen) {
                    bestLen = static_cast<int>(l);
                    bestDist = static_cast<int>(p - c);
                    if (l == maxLen) break;
                }
            }
            cand = prev_[c];
        }
        if (bestLen < 3) bestLen = 0;
    }

private:
    std::uint32_t hash(std::size_t p) const {
        const std::uint32_t v = (std::uint32_t(d_[p]) << 16) | (std::uint32_t(d_[p + 1]) << 8) | d_[p + 2];
        return (v * 2654435761u) >> 16;
    }
    const std::uint8_t* d_;
    std::size_t n_;
    std::vector<std::int32_t> head_, prev_;
};

Bytes zlibDeflate(const Bytes& raw) {
    Bytes z = {0x78, 0x9C};
    BitWriter bw(z);
    bw.put(1, 1);  // BFINAL
    bw.put(1, 2);  // BTYPE = 01 (Huffman fijo)
    const std::size_t n = raw.size();
    Matcher m(raw.data(), n);
    std::size_t p = 0;
    while (p < n) {
        int len, dist;
        m.find(p, len, dist);
        m.insert(p);
        if (len >= 3 && p + 1 < n) {
            int len2, dist2;
            m.find(p + 1, len2, dist2);
            if (len2 > len) len = 0;  // lazy: mejor emitir literal y tomar la siguiente
        }
        if (len >= 3) {
            putMatch(bw, len, dist);
            for (std::size_t i = 1; i < static_cast<std::size_t>(len); ++i) m.insert(p + i);
            p += static_cast<std::size_t>(len);
        } else {
            putLitLen(bw, raw[p]);
            ++p;
        }
    }
    putLitLen(bw, 256);
    bw.flush();
    putBe32(z, adler32(raw));
    return z;
}

// ---------------------------------------------------------------------------
// Filtros PNG
// ---------------------------------------------------------------------------
int paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

Bytes filterRows(int w, int h, const std::uint8_t* rgb, int stride, bool adaptive) {
    const std::size_t rowBytes = static_cast<std::size_t>(w) * 3;
    Bytes out;
    out.reserve(static_cast<std::size_t>(h) * (rowBytes + 1));
    std::array<Bytes, 5> cand;
    for (auto& c : cand) c.resize(rowBytes);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* cur = rgb + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        const std::uint8_t* prv = y ? cur - stride : nullptr;
        if (!adaptive) {
            out.push_back(0);
            out.insert(out.end(), cur, cur + rowBytes);
            continue;
        }
        long sums[5] = {0, 0, 0, 0, 0};
        for (std::size_t x = 0; x < rowBytes; ++x) {
            const int a = x >= 3 ? cur[x - 3] : 0;
            const int b = prv ? prv[x] : 0;
            const int c = (prv && x >= 3) ? prv[x - 3] : 0;
            const int v = cur[x];
            cand[0][x] = static_cast<std::uint8_t>(v);
            cand[1][x] = static_cast<std::uint8_t>(v - a);
            cand[2][x] = static_cast<std::uint8_t>(v - b);
            cand[3][x] = static_cast<std::uint8_t>(v - ((a + b) >> 1));
            cand[4][x] = static_cast<std::uint8_t>(v - paeth(a, b, c));
            for (int f = 0; f < 5; ++f) sums[f] += std::abs(static_cast<std::int8_t>(cand[f][x]));
        }
        int best = 0;
        for (int f = 1; f < 5; ++f)
            if (sums[f] < sums[best]) best = f;
        out.push_back(static_cast<std::uint8_t>(best));
        out.insert(out.end(), cand[static_cast<std::size_t>(best)].begin(),
                   cand[static_cast<std::size_t>(best)].end());
    }
    return out;
}

}  // namespace

std::vector<std::uint8_t> encodePngRgb(int w, int h, const std::uint8_t* rgb, int strideBytes,
                                       PngCompression c) {
    if (w <= 0 || h <= 0 || rgb == nullptr || strideBytes < w * 3) return {};

    const bool deflate = (c == PngCompression::Deflate);
    const Bytes raw = filterRows(w, h, rgb, strideBytes, deflate);
    Bytes z;
    if (deflate) {
        z = zlibDeflate(raw);
        if (z.size() > raw.size() + 5 * (raw.size() / 65535 + 1) + 6) z = zlibStored(raw);
    } else {
        z = zlibStored(raw);
    }

    Bytes out = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    Bytes ihdr;
    putBe32(ihdr, static_cast<std::uint32_t>(w));
    putBe32(ihdr, static_cast<std::uint32_t>(h));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    putChunk(out, "IHDR", ihdr);
    putChunk(out, "IDAT", z);
    putChunk(out, "IEND", {});
    return out;
}

}  // namespace mk2
