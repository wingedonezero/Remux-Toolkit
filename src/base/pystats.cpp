#include "base/pystats.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace rtk::pystats {

namespace {

using u128 = unsigned __int128;

// A whole number of any length, zero or more: 32 bits to a place, the lowest first.
class Whole {
  public:
    bool zero() const { return limbs_.empty(); }

    size_t bits() const {
        if (limbs_.empty()) return 0;
        return 32 * (limbs_.size() - 1) + static_cast<size_t>(std::bit_width(limbs_.back()));
    }

    // this += value << shift
    void add_shifted(u128 value, size_t shift) {
        size_t at = shift / 32;
        const unsigned within = shift % 32;
        // value << within, as up to five places
        uint32_t parts[5] = {static_cast<uint32_t>(value << within), 0, 0, 0, 0};
        const u128 high = within ? value >> (32 - within) : value >> 32;
        for (int i = 0; i < 4; i++) parts[i + 1] = static_cast<uint32_t>(high >> (32 * i));
        uint64_t carry = 0;
        for (int i = 0; i < 5 || carry; i++, at++) {
            if (limbs_.size() <= at) limbs_.resize(at + 1, 0);
            const uint64_t sum = static_cast<uint64_t>(limbs_[at]) + (i < 5 ? parts[i] : 0) + carry;
            limbs_[at] = static_cast<uint32_t>(sum);
            carry = sum >> 32;
        }
        trim();
    }

    int compare(const Whole &other) const {
        if (limbs_.size() != other.limbs_.size()) return limbs_.size() < other.limbs_.size() ? -1 : 1;
        for (size_t i = limbs_.size(); i-- > 0;)
            if (limbs_[i] != other.limbs_[i]) return limbs_[i] < other.limbs_[i] ? -1 : 1;
        return 0;
    }

    // this -= other (other must not be the larger)
    void subtract(const Whole &other) {
        int64_t borrow = 0;
        for (size_t i = 0; i < limbs_.size(); i++) {
            int64_t d = static_cast<int64_t>(limbs_[i]) - (i < other.limbs_.size() ? other.limbs_[i] : 0) - borrow;
            borrow = d < 0;
            limbs_[i] = static_cast<uint32_t>(d + (borrow ? (int64_t{1} << 32) : 0));
        }
        trim();
    }

    Whole times(uint64_t factor) const {
        Whole out;
        out.limbs_.assign(limbs_.size() + 2, 0);
        const uint64_t low = factor & 0xffffffffu, high = factor >> 32;
        for (size_t i = 0; i < limbs_.size(); i++) {
            uint64_t carry = 0;
            for (int part = 0; part < 2; part++) {
                const uint64_t f = part ? high : low;
                const uint64_t cur = out.limbs_[i + static_cast<size_t>(part)] + f * limbs_[i] + carry;
                out.limbs_[i + static_cast<size_t>(part)] = static_cast<uint32_t>(cur);
                carry = cur >> 32;
            }
            for (size_t at = i + 2; carry; at++) {
                const uint64_t cur = out.limbs_[at] + carry;
                out.limbs_[at] = static_cast<uint32_t>(cur);
                carry = cur >> 32;
            }
        }
        out.trim();
        return out;
    }

    Whole squared() const {
        Whole out;
        out.limbs_.assign(2 * limbs_.size() + 1, 0);
        for (size_t i = 0; i < limbs_.size(); i++) {
            uint64_t carry = 0;
            for (size_t j = 0; j < limbs_.size(); j++) {
                const uint64_t cur = out.limbs_[i + j] + static_cast<uint64_t>(limbs_[i]) * limbs_[j] + carry;
                out.limbs_[i + j] = static_cast<uint32_t>(cur);
                carry = cur >> 32;
            }
            for (size_t at = i + limbs_.size(); carry; at++) {
                const uint64_t cur = out.limbs_[at] + carry;
                out.limbs_[at] = static_cast<uint32_t>(cur);
                carry = cur >> 32;
            }
        }
        out.trim();
        return out;
    }

    // The number moved by shift bits: up (shift > 0) or down; lost is set
    // when a bit other than 0 falls off the low end.
    Whole shifted(int64_t shift, bool &lost) const {
        Whole out;
        if (shift >= 0) {
            out.add_shifted(0, 0);
            for (size_t i = 0; i < limbs_.size(); i++) out.add_shifted(limbs_[i], static_cast<size_t>(shift) + 32 * i);
            return out;
        }
        const size_t down = static_cast<size_t>(-shift), places = down / 32, within = down % 32;
        for (size_t i = 0; i < std::min(places, limbs_.size()); i++) lost = lost || limbs_[i] != 0;
        if (places < limbs_.size() && within && (limbs_[places] & ((uint32_t{1} << within) - 1))) lost = true;
        for (size_t i = places; i < limbs_.size(); i++) {
            uint64_t v = limbs_[i] >> within;
            if (within && i + 1 < limbs_.size()) v |= static_cast<uint64_t>(limbs_[i + 1]) << (32 - within);
            out.limbs_.push_back(static_cast<uint32_t>(v));
        }
        out.trim();
        return out;
    }

    // The whole part of this / divisor; lost is set when something is left over.
    Whole divided(uint64_t divisor, bool &lost) const {
        Whole out;
        out.limbs_.assign(limbs_.size(), 0);
        u128 rest = 0;
        for (size_t i = limbs_.size(); i-- > 0;) {
            const u128 cur = (rest << 32) | limbs_[i];
            out.limbs_[i] = static_cast<uint32_t>(cur / divisor);
            rest = cur % divisor;
        }
        lost = lost || rest != 0;
        out.trim();
        return out;
    }

    // The value, which must fit 128 bits.
    u128 low128() const {
        u128 out = 0;
        for (size_t i = std::min<size_t>(limbs_.size(), 4); i-- > 0;) out = (out << 32) | limbs_[i];
        return out;
    }

  private:
    std::vector<uint32_t> limbs_;
    void trim() {
        while (!limbs_.empty() && limbs_.back() == 0) limbs_.pop_back();
    }
};

// A finite float as mantissa * 2^exponent, the mantissa a whole number.
struct Parts {
    uint64_t mantissa;
    int exponent;
    bool negative;
};
Parts parts_of(double x) {
    const uint64_t raw = std::bit_cast<uint64_t>(x);
    const int field = static_cast<int>((raw >> 52) & 0x7ff);
    const uint64_t fraction = raw & ((uint64_t{1} << 52) - 1);
    return {field ? fraction | (uint64_t{1} << 52) : fraction, (field ? field : 1) - 1075, (raw >> 63) != 0};
}

// The float nearest (whole + a little) * 2^exponent, a half going to the
// even neighbour; "a little" is something above 0 and below 1 when more is
// set, nothing otherwise.
double rounded(const Whole &whole, bool more, int64_t exponent, bool negative) {
    if (whole.zero()) return 0.0; // (only reached with nothing left over)
    const int64_t width = static_cast<int64_t>(whole.bits());
    // how many low bits a float cannot hold: all past 53, or past the smallest float's own place
    const int64_t drop = std::max<int64_t>(width - 53, -1074 - exponent);
    bool lost = more;
    uint64_t mantissa;
    if (drop <= 0) {
        mantissa = static_cast<uint64_t>(whole.low128());
    } else {
        bool below_half_lost = more;
        const Whole kept = whole.shifted(-(drop - 1), below_half_lost); // one bit more than is kept
        const uint64_t with_half = static_cast<uint64_t>(kept.low128());
        mantissa = with_half >> 1;
        const bool half = with_half & 1;
        lost = below_half_lost;
        if (half && (lost || (mantissa & 1))) mantissa++;
    }
    const double value =
        std::ldexp(static_cast<double>(mantissa), static_cast<int>(std::max<int64_t>(drop, 0) + exponent));
    return negative ? -value : value;
}

u128 whole_root(u128 n) { // the largest r with r * r <= n
    u128 r = 0;
    for (int bit = 63; bit >= 0; bit--) {
        const u128 trial = r | (static_cast<u128>(1) << bit);
        if (trial * trial <= n) r = trial;
    }
    return r;
}

// The values as whole numbers over one power of two: their sum (as what is
// above and what is below zero) and the sum of their squares.
struct Sums {
    Whole above, below, squares;
    int exponent = 0; // every mantissa counts in units of 2^exponent
    bool finite = true;
};
Sums sums_of(std::span<const double> values) {
    Sums s;
    int lowest = 0;
    bool any = false;
    for (double v : values) {
        if (!std::isfinite(v)) s.finite = false;
        if (v == 0.0 || !std::isfinite(v)) continue;
        const int e = parts_of(v).exponent;
        lowest = any ? std::min(lowest, e) : e;
        any = true;
    }
    s.exponent = lowest;
    for (double v : values) {
        if (v == 0.0 || !std::isfinite(v)) continue;
        const Parts p = parts_of(v);
        const size_t up = static_cast<size_t>(p.exponent - lowest);
        (p.negative ? s.below : s.above).add_shifted(p.mantissa, up);
        s.squares.add_shifted(static_cast<u128>(p.mantissa) * p.mantissa, 2 * up);
    }
    return s;
}

} // namespace

double mean(std::span<const double> values) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (values.empty()) return nan;
    Sums s = sums_of(values);
    if (!s.finite) return nan;
    const bool negative = s.above.compare(s.below) < 0;
    Whole total = negative ? s.below : s.above;
    total.subtract(negative ? s.above : s.below);
    if (total.zero()) return 0.0;
    // total / n to 64 bits or more past what the division needs, so the rounding sees every bit that counts
    const int64_t up = std::max<int64_t>(0, 130 - static_cast<int64_t>(total.bits()));
    bool lost = false;
    const Whole quotient = total.shifted(up, lost).divided(values.size(), lost);
    return rounded(quotient, lost, static_cast<int64_t>(s.exponent) - up, negative);
}

double stdev(std::span<const double> values) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const uint64_t n = values.size();
    if (n < 2) return nan;
    Sums s = sums_of(values);
    if (!s.finite) return nan;
    // The sum of the squared distances from the mean, times n: n * (sum of squares) - (sum)^2.
    const bool negative = s.above.compare(s.below) < 0;
    Whole total = negative ? s.below : s.above;
    total.subtract(negative ? s.above : s.below);
    Whole spread = s.squares.times(n);
    spread.subtract(total.squared());
    if (spread.zero()) return 0.0;
    // variance = spread / (n * (n - 1)), in units of 2^(2 * exponent). Bring
    // spread to a length that leaves a quotient of 112 or 113 bits (moved by
    // an even number of bits, so the root moves by half of it), then take
    // the whole root: 56 or 57 bits, more than a float holds.
    const uint64_t divisor = n * (n - 1);
    int64_t up = 113 + static_cast<int64_t>(std::bit_width(divisor)) - static_cast<int64_t>(spread.bits());
    if (up % 2 != 0) up--;
    bool lost = false;
    const u128 quotient = spread.shifted(up, lost).divided(divisor, lost).low128();
    const u128 root = whole_root(quotient);
    lost = lost || root * root != quotient;
    Whole as_whole;
    as_whole.add_shifted(root, 0);
    return rounded(as_whole, lost, static_cast<int64_t>(s.exponent) - up / 2, false);
}

double builtin_sum(std::span<const double> values) {
    // CPython's sum() for floats (Python/bltinmodule.c: cs_add, cs_to_double)
    double high = 0.0, low = 0.0;
    for (const double x : values) {
        const double t = high + x;
        if (std::fabs(high) >= std::fabs(x))
            low += (high - t) + x;
        else
            low += (x - t) + high;
        high = t;
    }
    // (the carried error is left out when adding it would lose a sign or turn an overflow into "not a number")
    if (low != 0.0 && std::isfinite(low)) return high + low;
    return high;
}

double fsum(std::span<const double> values) {
    // CPython's math.fsum (Shewchuk): the running sum kept as parts that do
    // not overlap, so nothing is lost until the one rounding at the end.
    std::vector<double> partials;
    for (double x : values) {
        size_t kept = 0;
        for (double y : partials) {
            if (std::fabs(x) < std::fabs(y)) std::swap(x, y);
            const double hi = x + y;
            const double lo = y - (hi - x);
            if (lo != 0.0) partials[kept++] = lo;
            x = hi;
        }
        partials.resize(kept);
        if (x != 0.0) partials.push_back(x); // (a sum of nothing but zeros is +0.0, whatever their signs)
    }
    double hi = 0.0;
    size_t n = partials.size();
    if (n > 0) {
        hi = partials[--n];
        double lo = 0.0;
        while (n > 0) {
            const double x = hi, y = partials[--n];
            hi = x + y;
            lo = y - (hi - x);
            if (lo != 0.0) break;
        }
        // a sum exactly half way between two doubles: the parts below decide which
        if (n > 0 && ((lo < 0.0 && partials[n - 1] < 0.0) || (lo > 0.0 && partials[n - 1] > 0.0))) {
            const double y = lo * 2.0;
            const double x = hi + y;
            if (y == x - hi) hi = x;
        }
    }
    return hi;
}

double fmean(std::span<const double> values) {
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    return fsum(values) / static_cast<double>(values.size());
}

double median(std::span<const double> values) {
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::vector<double> sorted(values.begin(), values.end());
    std::sort(sorted.begin(), sorted.end());
    const size_t n = sorted.size();
    return n % 2 ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2;
}

} // namespace rtk::pystats
