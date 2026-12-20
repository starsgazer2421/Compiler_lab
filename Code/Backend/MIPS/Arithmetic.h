#pragma once

#include <iosfwd>
#include <utility>

namespace mips {

std::pair<int,int> divisionConstants(int divisor); // 非二次幂除数对应的乘数和移位量

// 最后一步才写入 dest，允许与 src 重合，只使用 $t1、$t2 和 HI/LO 作为暂存。
void constantDivide(std::ostream& out, const char* src, int divisor, bool remainder, const char* dest, const char* multiplier); // remainder 为真时取余数，否则取商
void constantMultiply(std::ostream& out, const char* src, int factor, const char* dest); // 优先将常量乘法改写为移位和加减

} // namespace mips
