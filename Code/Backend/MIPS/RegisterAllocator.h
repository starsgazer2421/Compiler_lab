#pragma once

#include "IR/Optimizer/IROptimizer.h"
#include <map>
#include <set>

namespace mips {

struct RegisterAllocator { // 以函数为单位分配寄存器和溢出槽
    RegisterAllocator(const ir::Function& function, const ir::FunctionFlow* flow);

    struct Address { // 可在使用时重新计算的地址
        int symbol; // 原对象的符号编号
        int offset; // 相对对象首地址的字节偏移
    };
    std::map<int, Address> addresses; // 可在使用点恢复的对象基址和字节偏移
    std::map<int, int> colors; // 临时值 → 颜色编号，叶函数优先映射到空闲寄存器
    std::map<int,int> spillSlots; // 不同时活跃的溢出区间可共享栈槽
    std::map<int,int> upper; // 已证明非负的临时值上界
    std::map<std::size_t,std::size_t> incoming; // 入口 Load 的位置 → 直接读取的形参下标
    std::set<int> usedParams; // 操作数中出现过的符号编号，用于筛出仍需保存的形参
    std::set<std::size_t> comparisons; // 可与下一条条件跳转合并的比较指令下标
    std::map<int,int> multipliers; // 常量除数 → 保存乘数的 $s 寄存器编号
    std::map<int,int> bases; // 静态对象编号 → 保存基址的 $s 寄存器编号
    int scratch = 0; // 不参与参数传递的调用者保存寄存器数
    int saved = 0; // 需要保存的 $s 寄存器个数
    bool saveRa = true; // 是否需要保存返回地址
    static const char* reg(int color); // 颜色编号 → 寄存器名
    const char* assigned(int temp) const; // 查询临时值分配到的寄存器，未着色时返回空指针
};

} // namespace mips
