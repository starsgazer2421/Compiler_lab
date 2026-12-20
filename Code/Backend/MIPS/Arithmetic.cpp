#include "Backend/MIPS/Arithmetic.h"

#include <cstdint>
#include <ostream>

namespace mips {
namespace {
int log2Floor(std::uint32_t n) { // 取最高有效位的下标
    int bits = 0;
    while (n > 1) { n >>= 1; ++bits; }
    return bits;
}

std::uint32_t magnitude(int n) { // 用无符号数表示绝对值，避免对 INT_MIN 直接取负
    return n < 0 ? 0u - static_cast<std::uint32_t>(n) : static_cast<std::uint32_t>(n);
}
}

void constantMultiply(std::ostream& out, const char* src, int factor, const char* dest) {
    const auto n = magnitude(factor);
    if (!n) { out << "\tmove " << dest << ", $zero\n"; return; }
    if ((n & (n-1)) == 0) { // 乘数的绝对值为 2 的幂，只需左移
        out << "\tsll " << dest << ", " << src << ", " << log2Floor(n) << '\n';
    } else if (((n-1) & (n-2)) == 0 || ((n+1) & n) == 0) { // 乘数的绝对值为 2^k ± 1，左移后再加减一次原值
        bool add = ((n-1) & (n-2)) == 0;
        out << "\tsll $t1, " << src << ", " << log2Floor(add ? n-1 : n+1) << '\n'
            << (add ? "\taddu" : "\tsubu") << " " << dest << ", $t1, " << src << '\n';
    } else {
        // 两轮移位加减共 4 条，不需要加载乘数。
        static constexpr int rules[][5] = {
#include "Backend/MIPS/MultiplyRules.inc"
        };
        for (const auto& [n, a, s, b, t] : rules) { // 两次移位加减对应的乘数为 (2^a + s) × 2^b + t
            if (factor != n) continue;
            out << "\tsll $t1, " << src << ", " << a << '\n'
                << (s > 0 ? "\taddu" : "\tsubu") << " $t1, $t1, " << src << '\n'
                << "\tsll $t1, $t1, " << b << '\n'
                << (t > 0 ? "\taddu" : "\tsubu") << " " << dest << ", $t1, " << src << '\n';
            return;
        }
        out << "\tli $t1, " << factor << "\n\tmul " << dest << ", " << src << ", $t1\n"; // 未找到合适的规则，直接按原乘数做有符号乘法
        return;
    }
    if (factor < 0) out << "\tsubu " << dest << ", $zero, " << dest << "\n";
}

std::pair<int,int> divisionConstants(int divisor) {
    const auto d = magnitude(divisor);
    if (!d || !(d & (d-1))) return {0,0}; // 移位即可处理，不需要乘数

    // 从最小移位量开始，正被除数的舍入误差必须小于 1/d，负数允许达到 1/d（最后加一）。
    int shift = 0;
    std::int64_t m;
    for (;;) {
        const auto scale = std::int64_t{1} << (32+shift);
        m = (scale + d - 1) / d;
        if (m*d - scale <= (std::int64_t{1} << (shift+1))) break;
        ++shift;
    }

    // 乘数超出有符号正数范围时用 m-2^32，乘积高位再补回被除数。
    const bool adjust = m >= (std::int64_t{1} << 31);
    if (adjust) m -= std::int64_t{1} << 32;
    return {static_cast<int>(m),shift};
}

void constantDivide(std::ostream& out, const char* src, int divisor, bool remainder, const char* dest, const char* multiplier) {
    const auto d = magnitude(divisor);
    const int k = log2Floor(d);
    if (d == 1) { // ±1 的余数为零
        if (remainder) out << "\tmove " << dest << ", $zero\n";
        else if (divisor < 0) out << "\tsubu " << dest << ", $zero, " << src << '\n';
        else out << "\tmove " << dest << ", " << src << '\n';
        return;
    }

    // 求余时要保留原被除数。除数为负时先求绝对值对应的商，最后再取负。
    const char* quotient = remainder || divisor < 0 ? "$t2" : dest;
    const bool power = (d & (d-1)) == 0;
    if (power) { // 负数先加 2^k-1，再右移得到向零截断的商
        if (k == 1) out << "\tsrl $t1, " << src << ", 31\n";
        else out << "\tsra $t1, " << src << ", 31\n\tsrl $t1, $t1, " << 32-k << '\n';
        out << "\taddu $t2, " << src << ", $t1\n";
        if (remainder && k <= 16) { // 取低 k 位，再减去前面加上的偏移
            out << "\tandi $t2, $t2, " << d-1 << "\n\tsubu " << dest << ", $t2, $t1\n";
            return;
        }
        out << "\tsra " << quotient << ", $t2, " << k << '\n';
    } else {
        const auto [m,shift] = divisionConstants(divisor);
        const bool adjust = m < 0;
        if (!multiplier) { // 只有未分配常驻寄存器的除数才在使用点加载乘数
            out << "\tli $t1, " << m << '\n';
            multiplier = "$t1";
        }
        out << "\tmult " << src << ", " << multiplier << "\n\tmfhi $t2\n";
        if (adjust) out << "\taddu $t2, $t2, " << src << '\n';
        if (shift) out << "\tsra $t2, $t2, " << shift << '\n';
        out << "\tsrl $t1, " << src << ", 31\n\taddu " << quotient << ", $t2, $t1\n";
    }

    if (remainder) { // 余数 = 被除数 − 商 × |除数|，复用常量乘法的移位加减规则
        if (power) out << "\tsll $t2, $t2, " << k << '\n';
        else constantMultiply(out,"$t2",static_cast<int>(d),"$t2");
        out << "\tsubu " << dest << ", " << src << ", $t2\n";
    } else if (divisor < 0) out << "\tsubu " << dest << ", $zero, $t2\n";
}

} // namespace mips
