#pragma once

#include "IR/IR.h"
#include <map>
#include <set>

namespace ir {

// 中间表示只在优化期间使用。块号同时作为导出时的标签号，-1 表示无后继。
struct Phi { // 汇合不同前驱传入的值
    Operand result; // 汇合后产生的新版本
    std::map<int, Operand> inputs; // 前驱块号 → 沿该边传入的值
};

struct SSABlock { // SSA 形式的基本块
    std::vector<Phi> phis; // 块入口的 φ 函数
    std::vector<Quad> code; // 块内四元式，标签和跳转单独处理
    Operand condition; // 条件跳转的判断值
    int taken = -1; // 条件成立时的目标块
    int next = -1; // 条件不成立时的后继或无条件后继
    bool reachable = false; // 从入口能否到达
};

struct Dominance { // 支配树
    explicit Dominance(const std::vector<SSABlock>& blocks);
    bool dominates(int a, int b) const; // 判断 a 是否支配 b
    std::vector<int> parent; // 块号 → 直接支配点，入口指向自身
};

struct SSA { // 单个函数的静态单赋值形式
    explicit SSA(const Function& function);
    std::vector<SSABlock> blocks; // 0 号块为虚拟入口
    int nextTemp = 0; // 下一个可用的临时值编号
    Operand temp(Type type) { return Operand::temp(nextTemp++, type); }
    void prune(); // 简化分支，清理失效的 φ 输入
    void forwardMemory(const std::set<int>& pure); // 跨基本块转发内存值
    bool reuseLoads(const std::set<int>& pure); // 跨分支复用已知读取，删除块内冗余写入
    void sinkExpressions(); // 表达式下沉
    void simplify(const std::set<int>& pure); // 常量传播与值编号
    bool optimizeLoops(int& budget, bool expand, const std::set<int>& pure); // 循环优化
    void foldOffsets(); // 将常下标寻址并入访存指令
    void lower(Function& function); // 转回普通四元式
};

inline bool same(Operand a, Operand b) {
    return a.kind == b.kind && a.type == b.type && a.value == b.value;
}
inline bool temporary(Operand a) { return a.kind == OperandKind::Temporary; }
inline bool immediate(Operand a) { return a.kind == OperandKind::Immediate; }

Operand fold(const Quad& q); // 统一处理常量运算和不能安全折叠的情况
std::set<int> optimizeCalls(Module& module); // 优化调用并返回纯函数的符号编号集合
void foldReadOnlyGlobals(Module& module); // 折叠只读静态标量
void splitArrays(Function& function, int& symbol); // 将小数组按元素拆成局部标量
void simplifyJumps(Function& function); // 简化跳转并删除无用标签

} // namespace ir
