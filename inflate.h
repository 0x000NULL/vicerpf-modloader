// Unpacks a zlib stream (RFC 1950, 1951) to see how many bytes it takes and how many it gives. What it unpacks to isn't
// kept. It takes and refuses the streams zlib does (test/inflate_check.py).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

struct Unpacked {
    bool whole = false;  // it ends, within the bytes and the limit, and its checksum is right
    size_t used = 0;     // the stream's bytes, the checksum included
    uint64_t size = 0;   // the bytes it unpacks to
};

class Unpacker {
public:
    Unpacker(const uint8_t* in, size_t n, uint64_t limit) : in_(in), n_(n), limit_(limit), window_(kWindow) {}

    Unpacked run() {
        Unpacked u;
        if (n_ < 2 || (in_[0] & 15) != 8 || in_[0] >> 4 > 7 || (in_[0] << 8 | in_[1]) % 31 || in_[1] & 0x20) return u;
        at_ = 2;
        for (bool last = false; !last && !bad_;) {
            last = bits(1) != 0;
            switch (bits(2)) {
                case 0: stored(); break;
                case 1: fixedCodes(); break;
                case 2: ownCodes(); break;
                default: bad_ = true;
            }
        }
        bits(have_ & 7);  // to the next whole byte
        uint32_t sum = 0;
        for (int i = 0; i < 4; i++) sum = sum << 8 | bits(8);
        settle();
        if (bad_ || sum != (b_ << 16 | a_)) return u;
        u.whole = true;
        u.used = at_ - have_ / 8;
        u.size = size_;
        return u;
    }

private:
    static constexpr size_t kWindow = 32768;
    static constexpr int kLongest = 15;

    struct Codes {
        uint16_t count[kLongest + 1] = {};  // codes of each length
        uint16_t symbol[288] = {};          // in the order of their codes
    };

    uint32_t bits(int n) {
        while (have_ < n) {
            if (at_ == n_) { bad_ = true; return 0; }
            hold_ |= static_cast<uint32_t>(in_[at_++]) << have_;
            have_ += 8;
        }
        const uint32_t v = hold_ & ((1u << n) - 1);
        hold_ >>= n;
        have_ -= n;
        return v;
    }

    void settle() {
        a_ %= 65521;
        b_ %= 65521;
        unsettled_ = 0;
    }

    void put(uint8_t v) {
        if (size_ == limit_) { bad_ = true; return; }
        window_[size_++ % kWindow] = v;
        a_ += v;
        b_ += a_;
        if (++unsettled_ == 5000) settle();  // well before the sums reach 32 bits
    }

    // The codes for symbols whose lengths these are. False for lengths no codes can have. ALL: every code has to be in use;
    // without it a single code of one bit, or none at all, will do, as in zlib.
    static bool make(Codes& c, const uint8_t* lengths, int n, bool all) {
        c = Codes();
        for (int i = 0; i < n; i++) c.count[lengths[i]]++;
        const bool few = c.count[0] >= n - 1 && c.count[0] + c.count[1] == n;
        c.count[0] = 0;
        int left = 1;
        uint16_t start[kLongest + 2] = {};
        for (int len = 1; len <= kLongest; len++) {
            left = left * 2 - c.count[len];
            if (left < 0) return false;
            start[len + 1] = static_cast<uint16_t>(start[len] + c.count[len]);
        }
        for (int i = 0; i < n; i++)
            if (lengths[i]) c.symbol[start[lengths[i]]++] = static_cast<uint16_t>(i);
        return !left || (few && !all);
    }

    int symbol(const Codes& c) {
        int code = 0, first = 0, before = 0;  // the first code of this length, and the symbols of the shorter ones
        for (int len = 1; len <= kLongest; len++) {
            code |= static_cast<int>(bits(1));
            if (bad_) return 0;
            if (code - first < c.count[len]) return c.symbol[before + code - first];
            before += c.count[len];
            first = (first + c.count[len]) << 1;
            code <<= 1;
        }
        bad_ = true;
        return 0;
    }

    void stored() {
        bits(have_ & 7);
        const uint32_t n = bits(16);
        if (bits(16) != (n ^ 0xFFFF)) bad_ = true;
        for (uint32_t i = 0; i < n && !bad_; i++) {
            const uint8_t v = static_cast<uint8_t>(bits(8));
            if (!bad_) put(v);
        }
    }

    void fixedCodes() {
        uint8_t lengths[288];
        for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        Codes text, away;
        make(text, lengths, 288, true);
        for (int i = 0; i < 32; i++) lengths[i] = 5;
        make(away, lengths, 32, true);
        data(text, away);
    }

    void ownCodes() {
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nText = static_cast<int>(bits(5)) + 257, nFar = static_cast<int>(bits(5)) + 1, nLengths = static_cast<int>(bits(4)) + 4;
        if (nText > 286 || nFar > 30) bad_ = true;
        uint8_t lengths[320] = {};
        for (int i = 0; i < nLengths; i++) lengths[order[i]] = static_cast<uint8_t>(bits(3));
        Codes c, away;
        if (bad_ || !make(c, lengths, 19, true)) { bad_ = true; return; }
        for (int i = 0; i < nText + nFar;) {
            const int s = symbol(c);
            if (bad_) return;
            if (s < 16) { lengths[i++] = static_cast<uint8_t>(s); continue; }
            if (s == 16 && !i) { bad_ = true; return; }
            const uint8_t same = s == 16 ? lengths[i - 1] : 0;
            int times = s == 16 ? 3 + static_cast<int>(bits(2)) : s == 17 ? 3 + static_cast<int>(bits(3)) : 11 + static_cast<int>(bits(7));
            if (bad_ || i + times > nText + nFar) { bad_ = true; return; }
            while (times--) lengths[i++] = same;
        }
        if (!lengths[256] || !make(c, lengths, nText, false) || !make(away, lengths + nText, nFar, false)) { bad_ = true; return; }
        data(c, away);
    }

    void data(const Codes& text, const Codes& away) {
        static const uint16_t length[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t lengthBits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        while (!bad_) {
            int s = symbol(text);
            if (bad_ || s == 256) return;
            if (s < 256) { put(static_cast<uint8_t>(s)); continue; }
            s -= 257;
            if (s >= 29) break;
            uint32_t n = length[s] + bits(lengthBits[s]);
            const int d = symbol(away);
            if (bad_ || d >= 30) break;
            const int more = d < 4 ? 0 : d / 2 - 1;
            const uint32_t back = d < 4 ? d + 1 : ((2u + d % 2) << more) + 1 + bits(more);
            if (bad_ || back > size_) break;
            while (n-- && !bad_) put(window_[(size_ - back) % kWindow]);
        }
        bad_ = true;
    }

    const uint8_t* in_;
    size_t n_, at_ = 0;
    uint64_t limit_, size_ = 0;
    std::vector<uint8_t> window_;
    uint32_t hold_ = 0, a_ = 1, b_ = 0;
    int have_ = 0, unsettled_ = 0;
    bool bad_ = false;
};

// The zlib stream at the start of these N bytes. One that gives more than LIMIT bytes isn't whole.
inline Unpacked unpack(const uint8_t* in, size_t n, uint64_t limit) { return Unpacker(in, n, limit).run(); }
