#include "base/pytext.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>

namespace rtk::py {

namespace {

#define RTK_PYTABLES_DIGITS
#define RTK_PYTABLES_CASE
#define RTK_PYTABLES_LETTERS
#include "base/pytables.inc"
#undef RTK_PYTABLES_LETTERS
#undef RTK_PYTABLES_CASE
#undef RTK_PYTABLES_DIGITS

// Whether c lies in one of the ranges (in rising order).
template <size_t N> bool in_ranges(const char32_t (&ranges)[N][2], char32_t c) {
    size_t lo = 0;
    size_t hi = N;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (ranges[mid][1] < c)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < N && ranges[lo][0] <= c;
}

// One character of UTF-8 text at position i: its code point and length.
// A byte that is not part of valid UTF-8 counts as U+FFFD with length 1, so
// callers always advance and never mistake it for a space or a line end.
struct Decoded {
    char32_t code;
    size_t length;
};

Decoded decode_at(std::string_view text, size_t i) {
    const auto b = static_cast<unsigned char>(text[i]);
    const size_t length = b < 0x80 ? 1 : (b >> 5) == 0x6 ? 2 : (b >> 4) == 0xE ? 3 : (b >> 3) == 0x1E ? 4 : 0;
    if (length == 0 || i + length > text.size()) return {0xFFFD, 1};
    char32_t code = length == 1 ? b : b & (0xFFu >> (length + 1));
    for (size_t k = 1; k < length; k++) {
        const auto next = static_cast<unsigned char>(text[i + k]);
        if ((next & 0xC0) != 0x80) return {0xFFFD, 1};
        code = (code << 6) | (next & 0x3Fu);
    }
    return {code, length};
}

bool is_continuation(std::string_view bytes, size_t i, unsigned char low = 0x80, unsigned char high = 0xBF) {
    if (i >= bytes.size()) return false;
    const auto b = static_cast<unsigned char>(bytes[i]);
    return b >= low && b <= high;
}

} // namespace

int64_t round_half_even(double x) {
    return static_cast<int64_t>(std::nearbyint(x));
}

double round_digits(double x, int ndigits) {
    if (!std::isfinite(x)) return x;
    return std::strtod(std::format("{:.{}f}", x, ndigits).c_str(), nullptr);
}

std::string repr_float(double x) {
    if (std::isnan(x)) return "nan";
    if (std::isinf(x)) return x < 0 ? "-inf" : "inf";
    // The shortest digits that read back as x, as d.ddde+XX.
    char text[40];
    const auto end = std::to_chars(text, text + sizeof text, x, std::chars_format::scientific).ptr;
    std::string_view all(text, static_cast<size_t>(end - text));
    std::string out;
    if (all.front() == '-') out += '-', all.remove_prefix(1);
    const size_t e = all.find('e');
    std::string digits;
    for (char c : all.substr(0, e))
        if (c != '.') digits += c;
    const int exponent = std::atoi(std::string(all.substr(e + 1)).c_str());
    const int point = exponent + 1; // digits before the decimal point
    if (point > 16 || point <= -4) {
        out += digits[0];
        if (digits.size() > 1) out += '.' + digits.substr(1);
        out += std::format("e{}{:02d}", exponent < 0 ? '-' : '+', std::abs(exponent));
    } else if (point <= 0) {
        out += "0." + std::string(static_cast<size_t>(-point), '0') + digits;
    } else if (static_cast<size_t>(point) >= digits.size()) {
        out += digits + std::string(static_cast<size_t>(point) - digits.size(), '0') + ".0";
    } else {
        out += digits.substr(0, static_cast<size_t>(point)) + '.' + digits.substr(static_cast<size_t>(point));
    }
    return out;
}

double int_true_divide(__int128 a, int64_t b) {
    const bool negative = (a < 0) != (b < 0);
    unsigned __int128 ua = a < 0 ? -static_cast<unsigned __int128>(a) : static_cast<unsigned __int128>(a);
    const unsigned __int128 ub = b < 0 ? -static_cast<unsigned __int128>(b) : static_cast<unsigned __int128>(b);
    if (ua == 0) return negative ? -0.0 : 0.0; // 0 / -7 is -0.0 in Python

    // The quotient's first 55 significant bits (53 for the double, 2 to
    // round with), and whether anything non-zero lies below them.
    unsigned __int128 mantissa = ua / ub, rest = ua % ub;
    int exponent = 0;
    auto bits = [](unsigned __int128 v) {
        int n = 0;
        while (v) n++, v >>= 1;
        return n;
    };
    bool sticky;
    if (const int have = bits(mantissa); have >= 55) {
        const int drop = have - 55;
        sticky = rest != 0 || (drop > 0 && (mantissa & ((static_cast<unsigned __int128>(1) << drop) - 1)) != 0);
        mantissa >>= drop;
        exponent = drop;
    } else {
        // Long division for the bits after the point (rest < ub < 2^64, so doubling it fits).
        while (bits(mantissa) < 55) {
            rest <<= 1;
            mantissa <<= 1;
            if (rest >= ub) {
                rest -= ub;
                mantissa |= 1;
            }
            exponent--;
        }
        sticky = rest != 0;
    }
    const unsigned low = static_cast<unsigned>(mantissa & 3);
    mantissa >>= 2;
    exponent += 2;
    // low is the two bits below the double's last: 3 is above a half, 2 is a
    // half (up when anything follows, else to the even one), 0 and 1 below.
    if (low == 3 || (low == 2 && (sticky || (mantissa & 1)))) mantissa++;
    const double value = std::ldexp(static_cast<double>(static_cast<uint64_t>(mantissa)), exponent);
    return negative ? -value : value;
}

double sum(std::span<const double> values) {
    double total = 0.0, correction = 0.0;
    for (const double x : values) {
        const double t = total + x;
        correction += std::fabs(total) >= std::fabs(x) ? (total - t) + x : (x - t) + total;
        total = t;
    }
    // Not when the correction is not finite: it must not turn an infinite sum into a NaN.
    if (correction != 0.0 && std::isfinite(correction)) total += correction;
    return total;
}

std::string repr_str(std::string_view text) {
    const bool has_single = text.find('\'') != std::string_view::npos;
    const bool has_double = text.find('"') != std::string_view::npos;
    const char quote = has_single && !has_double ? '"' : '\'';
    std::string out(1, quote);
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == quote || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (byte < 0x20 || byte == 0x7F) {
            static const char digits[] = "0123456789abcdef";
            out += "\\x";
            out += digits[byte >> 4];
            out += digits[byte & 15];
        } else {
            out += c;
        }
    }
    return out + quote;
}

bool is_space(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

bool is_blank(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const Decoded d = decode_at(text, i);
        if (!is_space(d.code)) return false;
        i += d.length;
    }
    return true;
}

std::string strip(std::string_view text) {
    size_t begin = 0;
    while (begin < text.size()) {
        const Decoded d = decode_at(text, begin);
        if (!is_space(d.code)) break;
        begin += d.length;
    }
    size_t end = begin, i = begin;
    while (i < text.size()) {
        const Decoded d = decode_at(text, i);
        i += d.length;
        if (!is_space(d.code)) end = i;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string rstrip(std::string_view text) {
    size_t end = 0, i = 0;
    while (i < text.size()) {
        const Decoded d = decode_at(text, i);
        i += d.length;
        if (!is_space(d.code)) end = i;
    }
    return std::string(text.substr(0, end));
}

std::string rstrip_newlines(std::string_view text) {
    while (!text.empty() && text.back() == '\n') text.remove_suffix(1);
    return std::string(text);
}

std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    size_t start = std::string_view::npos;
    for (size_t i = 0; i < text.size();) {
        const Decoded d = decode_at(text, i);
        if (is_space(d.code)) {
            if (start != std::string_view::npos) out.emplace_back(text.substr(start, i - start));
            start = std::string_view::npos;
        } else if (start == std::string_view::npos) {
            start = i;
        }
        i += d.length;
    }
    if (start != std::string_view::npos) out.emplace_back(text.substr(start));
    return out;
}

std::vector<std::string> splitlines_keepends(std::string_view text) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i < text.size();) {
        const Decoded d = decode_at(text, i);
        size_t end = i + d.length;
        const bool boundary = d.code == '\n' || d.code == '\r' || d.code == 0x0B || d.code == 0x0C ||
                              (d.code >= 0x1C && d.code <= 0x1E) || d.code == 0x85 || d.code == 0x2028 ||
                              d.code == 0x2029;
        if (boundary) {
            if (d.code == '\r' && end < text.size() && text[end] == '\n') end++; // \r\n is one ending
            out.emplace_back(text.substr(start, end - start));
            start = end;
        }
        i = end;
    }
    if (start < text.size()) out.emplace_back(text.substr(start));
    return out;
}

std::string decode_utf8_replace(std::string_view bytes) {
    static const std::string_view replacement = "\xEF\xBF\xBD";
    std::string out;
    out.reserve(bytes.size());
    for (size_t i = 0; i < bytes.size();) {
        const auto b = static_cast<unsigned char>(bytes[i]);
        if (b < 0x80) {
            out += bytes[i++];
            continue;
        }
        // How many bytes this sequence needs, and the range its second byte
        // must be in (which rules out overlong forms, surrogates and code
        // points past U+10FFFF).
        size_t need = 0;
        unsigned char low = 0x80, high = 0xBF;
        if (b >= 0xC2 && b <= 0xDF) {
            need = 2;
        } else if (b >= 0xE0 && b <= 0xEF) {
            need = 3;
            if (b == 0xE0) low = 0xA0;
            if (b == 0xED) high = 0x9F;
        } else if (b >= 0xF0 && b <= 0xF4) {
            need = 4;
            if (b == 0xF0) low = 0x90;
            if (b == 0xF4) high = 0x8F;
        }
        // The well-formed bytes this sequence starts with. A bad sequence is
        // replaced as a whole up to, not including, the byte that broke it.
        size_t good = 0;
        if (need >= 2) {
            good = 1;
            if (is_continuation(bytes, i + 1, low, high)) {
                good = 2;
                while (good < need && is_continuation(bytes, i + good)) good++;
            }
        }
        if (need >= 2 && good == need) {
            out += bytes.substr(i, need);
            i += need;
        } else {
            out += replacement;
            i += good == 0 ? 1 : good;
        }
    }
    return out;
}

std::string universal_newlines(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\r') {
            out += '\n';
            if (i + 1 < text.size() && text[i + 1] == '\n') i++;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string lower(std::string_view text) {
    const std::u32string in = code_points(text);
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        const char32_t c = in[i];
        if (c == 0x3A3) {
            // CPython's handle_capital_sigma: final when the nearest character before it that is not
            // case-ignorable is cased, and the nearest such character after it is not (or there is none)
            size_t before = i;
            while (before > 0 && in_ranges(kCaseIgnorableRanges, in[before - 1])) before--;
            bool final_form = before > 0 && in_ranges(kCasedRanges, in[before - 1]);
            if (final_form) {
                size_t after = i + 1;
                while (after < in.size() && in_ranges(kCaseIgnorableRanges, in[after])) after++;
                final_form = after == in.size() || !in_ranges(kCasedRanges, in[after]);
            }
            append_utf8(out, final_form ? 0x3C2 : 0x3C3);
        } else if (c == 0x130) {
            append_utf8(out, U'i');
            append_utf8(out, 0x307);
        } else {
            size_t lo = 0;
            size_t hi = std::size(kLowerPairs);
            while (lo < hi) {
                const size_t mid = (lo + hi) / 2;
                if (kLowerPairs[mid][0] < c)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            append_utf8(out, lo < std::size(kLowerPairs) && kLowerPairs[lo][0] == c ? kLowerPairs[lo][1] : c);
        }
    }
    return out;
}

bool is_alnum(char32_t c) {
    return in_ranges(kIsAlnumRanges, c);
}

bool is_alpha(char32_t c) {
    return in_ranges(kIsAlphaRanges, c);
}

bool is_upper(std::string_view text) {
    bool capital = false;
    for (char32_t c : code_points(text)) {
        if (in_ranges(kIsLowerOrTitleRanges, c)) return false;
        capital = capital || in_ranges(kIsUpperRanges, c);
    }
    return capital;
}

bool is_space_text(std::string_view text) {
    const std::u32string all = code_points(text);
    return !all.empty() && std::all_of(all.begin(), all.end(), [](char32_t c) { return is_space(c); });
}

int decimal_digit(char32_t c) {
    if (c < 0x80) return c >= '0' && c <= '9' ? static_cast<int>(c - '0') : -1;
    for (const auto &range : kDecimalRanges)
        if (c >= range[0] && c <= range[1]) return static_cast<int>((c - range[0]) % 10);
    return -1;
}

bool is_digit_text(std::string_view text) {
    if (text.empty()) return false;
    for (size_t i = 0; i < text.size();) {
        const Decoded d = decode_at(text, i);
        bool digit = false;
        for (const auto &range : kIsDigitRanges)
            if (d.code >= range[0] && d.code <= range[1]) digit = true;
        if (!digit) return false;
        i += d.length;
    }
    return true;
}

std::optional<int64_t> to_int(std::string_view raw) {
    // int() ignores whitespace around the number.
    const std::u32string text = code_points(strip(raw));
    size_t i = 0;
    bool negative = false;
    if (i < text.size() && (text[i] == U'+' || text[i] == U'-')) negative = text[i++] == U'-';
    if (i >= text.size()) return std::nullopt;
    // Built up as a negative number: the most negative 64-bit value has no
    // positive counterpart.
    int64_t value = 0;
    bool last_was_digit = false;
    for (; i < text.size(); i++) {
        if (text[i] == U'_') {
            // only between two digits
            if (!last_was_digit || i + 1 >= text.size()) return std::nullopt;
            last_was_digit = false;
            continue;
        }
        const int digit = decimal_digit(text[i]);
        if (digit < 0) return std::nullopt;
        if (__builtin_mul_overflow(value, 10, &value) || __builtin_sub_overflow(value, digit, &value))
            return std::nullopt;
        last_was_digit = true;
    }
    if (!last_was_digit) return std::nullopt;
    if (negative) return value;
    if (value == INT64_MIN) return std::nullopt;
    return -value;
}

std::optional<double> to_float(std::string_view raw) {
    const std::u32string text = code_points(strip(raw));
    size_t i = 0;
    bool negative = false;
    if (i < text.size() && (text[i] == U'+' || text[i] == U'-')) negative = text[i++] == U'-';
    // inf, infinity, nan: in any case
    std::string word;
    for (size_t k = i; k < text.size() && text[k] < 0x80; k++)
        word += static_cast<char>(text[k] >= 'A' && text[k] <= 'Z' ? text[k] + 32 : text[k]);
    if (word.size() == text.size() - i) {
        if (word == "inf" || word == "infinity") return negative ? -HUGE_VAL : HUGE_VAL;
        if (word == "nan") return negative ? -std::nan("") : std::nan("");
    }
    // The number in plain ASCII, underscores gone, as the grammar allows them: digits [. digits] [e [sign] digits]
    std::string plain;
    const auto digits = [&]() {
        size_t count = 0;
        bool last_was_digit = false;
        while (i < text.size()) {
            if (text[i] == U'_') {
                if (!last_was_digit || i + 1 >= text.size() || decimal_digit(text[i + 1]) < 0)
                    return static_cast<size_t>(-1);
                last_was_digit = false;
                i++;
                continue;
            }
            const int digit = decimal_digit(text[i]);
            if (digit < 0) break;
            plain += static_cast<char>('0' + digit);
            last_was_digit = true;
            count++;
            i++;
        }
        return count;
    };
    const size_t whole = digits();
    if (whole == static_cast<size_t>(-1)) return std::nullopt;
    size_t fraction = 0;
    if (i < text.size() && text[i] == U'.') {
        i++;
        plain += '.';
        fraction = digits();
        if (fraction == static_cast<size_t>(-1)) return std::nullopt;
    }
    if (whole + fraction == 0) return std::nullopt;
    if (i < text.size() && (text[i] == U'e' || text[i] == U'E')) {
        i++;
        plain += 'e';
        if (i < text.size() && (text[i] == U'+' || text[i] == U'-')) plain += static_cast<char>(text[i++]);
        const size_t exponent = digits();
        if (exponent == 0 || exponent == static_cast<size_t>(-1)) return std::nullopt;
    }
    if (i != text.size()) return std::nullopt;
    if (plain.front() == '.') plain.insert(plain.begin(), '0'); // from_chars wants a digit first
    double value = 0;
    const auto read = std::from_chars(plain.data(), plain.data() + plain.size(), value);
    if (read.ec == std::errc::result_out_of_range) {
        // Too large is infinity, too small is zero. Which of the two: where the
        // first digit that is not 0 stands, counted from the decimal point,
        // plus the exponent (far beyond 64 bits only for a number that is one
        // of the two anyway).
        const size_t e = plain.find('e');
        const std::string_view mantissa = std::string_view(plain).substr(0, e);
        const size_t point = std::min(mantissa.find('.'), mantissa.size());
        const size_t first = mantissa.find_first_not_of("0.");
        double place = first < point ? static_cast<double>(point - first) : -static_cast<double>(first - point);
        if (e != std::string::npos) place += std::strtod(plain.c_str() + e + 1, nullptr);
        value = place < 0 ? 0.0 : HUGE_VAL;
    } else if (read.ec != std::errc() || read.ptr != plain.data() + plain.size()) {
        return std::nullopt;
    }
    return negative ? -value : value;
}

std::string casefold(std::string_view text) {
    std::string out;
    for (const char32_t c : code_points(text)) {
        size_t lo = 0;
        size_t hi = std::size(kCasefold);
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (kCasefold[mid][0] < c)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo < std::size(kCasefold) && kCasefold[lo][0] == c) {
            for (size_t i = 1; i < 4 && kCasefold[lo][i] != 0; i++) append_utf8(out, kCasefold[lo][i]);
        } else {
            append_utf8(out, c);
        }
    }
    return out;
}

std::string lower_for_compare(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const auto b = static_cast<unsigned char>(text[i]);
        if (b >= 'A' && b <= 'Z') {
            out += static_cast<char>(b + 32);
            i++;
        } else if (b == 0xE2 && text.substr(i, 3) == "\xE2\x84\xAA") { // U+212A, the Kelvin sign
            out += 'k';
            i += 3;
        } else {
            out += text[i++];
        }
    }
    return out;
}

std::vector<std::string> splitlines(std::string_view text) {
    std::vector<std::string> out = splitlines_keepends(text);
    for (std::string &line : out) {
        if (line.ends_with("\r\n")) {
            line.resize(line.size() - 2);
            continue;
        }
        // the ending is the line's last character, if it is one of the endings
        size_t last = line.size();
        while (last > 0 && (static_cast<unsigned char>(line[last - 1]) & 0xC0) == 0x80) last--;
        if (last == 0) continue;
        const Decoded d = decode_at(line, last - 1);
        if (d.code == '\n' || d.code == '\r' || d.code == 0x0B || d.code == 0x0C ||
            (d.code >= 0x1C && d.code <= 0x1E) || d.code == 0x85 || d.code == 0x2028 || d.code == 0x2029)
            line.resize(last - 1);
    }
    return out;
}

std::u32string code_points(std::string_view text) {
    std::u32string out;
    for (size_t i = 0; i < text.size();) {
        const Decoded d = decode_at(text, i);
        out += d.code;
        i += d.length;
    }
    return out;
}

void append_utf8(std::string &out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

std::string utf8(std::u32string_view text) {
    std::string out;
    for (char32_t c : text) append_utf8(out, c);
    return out;
}

std::string shell_quote(std::string_view text) {
    if (text.empty()) return "''";
    bool safe = true;
    for (char c : text) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '@' || c == '%' || c == '+' || c == '=' || c == ':' || c == ',' || c == '.' || c == '/' ||
                        c == '-';
        if (!ok) {
            safe = false;
            break;
        }
    }
    if (safe) return std::string(text);
    std::string out = "'";
    for (char c : text) {
        if (c == '\'')
            out += "'\"'\"'";
        else
            out += c;
    }
    return out + "'";
}

std::string upper_ascii(std::string_view text) {
    std::string out(text);
    for (char &c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string capitalize_ascii(std::string_view text) {
    std::string out = lower_ascii(text);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
    return out;
}

std::string path_name(std::string_view path) {
    // The last part of the path as pathlib sees it: "." and "/" have no parts.
    const std::string whole = path_str(path);
    if (whole == "." || whole == "/" || whole == "//") return "";
    const size_t slash = whole.rfind('/');
    return slash == std::string::npos ? whole : whole.substr(slash + 1);
}

std::string path_stem(std::string_view path) {
    const std::string name = path_name(path);
    const size_t dot = name.rfind('.');
    // A leading dot is part of the name, and a trailing dot is no suffix.
    if (dot == std::string::npos || dot == 0 || dot == name.size() - 1) return name;
    return name.substr(0, dot);
}

std::string path_str(std::string_view path) {
    if (path.empty()) return ".";
    const bool absolute = path.front() == '/';
    // POSIX keeps exactly two leading slashes apart from one; pathlib does too.
    const bool two = path.size() >= 2 && path[1] == '/' && (path.size() == 2 || path[2] != '/');
    std::string out;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') i++;
        size_t end = path.find('/', i);
        if (end == std::string_view::npos) end = path.size();
        std::string_view part = path.substr(i, end - i);
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            out += part;
        }
        i = end;
    }
    if (absolute) return (two ? "//" : "/") + out;
    return out.empty() ? "." : out;
}

std::string path_join(std::string_view dir, std::string_view name) {
    if (!name.empty() && name.front() == '/') return path_str(name);
    if (name.empty()) return path_str(dir);
    // An empty folder is the current one: the name alone, not "/name".
    if (dir.empty()) return path_str(name);
    std::string joined(dir);
    if (joined.back() != '/') joined += '/';
    return path_str(joined + std::string(name));
}

std::string path_with_suffix(std::string_view path, std::string_view suffix) {
    const std::string whole = path_str(path);
    const size_t slash = whole.rfind('/');
    const std::string dir = slash == std::string::npos ? "" : whole.substr(0, slash + 1);
    const std::string name = slash == std::string::npos ? whole : whole.substr(slash + 1);
    return dir + path_stem(name) + std::string(suffix);
}

} // namespace rtk::py
