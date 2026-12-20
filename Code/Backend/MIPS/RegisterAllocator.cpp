#include "Backend/MIPS/RegisterAllocator.h"
#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace mips {
using namespace ir;

const char* RegisterAllocator::reg(int color) {
    static constexpr const char* names[] = {"$s0","$s1","$s2","$s3","$s4","$s5","$s6","$s7"};
    return names[color];
}

const char* RegisterAllocator::assigned(int temp) const {
    auto it = colors.find(temp);
    if (it == colors.end()) return nullptr;
    // 不跨调用的值从高到低借用未传参的 $a 寄存器。
    static constexpr const char* extra[] = {"$v1","$a3","$a2","$a1"};
    const int color = it->second;
    return color < scratch ? extra[color] : reg(color - scratch);
}

RegisterAllocator::RegisterAllocator(const Function& function, const FunctionFlow* flow) {
    if (!flow) return; // 关闭优化时沿用每个临时值一个栈槽的方案
    saveRa = false;
    const auto& code = function.instructions;
    std::map<int,int> uses, definitions; // 临时值编号 → 使用次数、定义次数
    for (const auto& q : code) if (temporary(q.result)) ++definitions[q.result.value];
    for (const auto& q : code) {
        if (q.op == Op::Call || q.op == Op::ReadString) saveRa = true; // 读字符串也会通过 jal 调用辅助函数
        for (auto a : {q.arg1,q.arg2}) {
            if (temporary(a)) ++uses[a.value];
            if (a.kind == OperandKind::Symbol) usedParams.insert(a.value);
        }
        // 多定义的边复制不能直接继承某一条路径的范围。
        if (temporary(q.result) && definitions.at(q.result.value) == 1) {
            if (q.result.type == Type::Char || (q.op == Op::ToInt && q.arg1.type == Type::Char))
                upper[q.result.value] = 255; // char 零扩展后仍在 [0, 255] 内
            if ((q.op >= Op::Eq && q.op <= Op::Ge) || q.op == Op::Not) upper[q.result.value] = 1;
            if ((q.op == Op::Div || q.op == Op::Mod) && immediate(q.arg2) && q.arg2.value > 0 &&
                temporary(q.arg1) && upper.count(q.arg1.value)) {
                const int bound = upper.at(q.arg1.value);
                upper[q.result.value] = q.op == Op::Div ? bound/q.arg2.value : std::min(bound,q.arg2.value-1);
            }
        }
        if (q.op == Op::Addr) addresses[q.result.value] = {q.arg1.value,0};
        if (q.op == Op::IndexAddr && definitions.at(q.result.value) == 1 && immediate(q.arg2) && temporary(q.arg1) && addresses.count(q.arg1.value)) {
            auto addr = addresses.at(q.arg1.value);
            auto offset = addr.offset + std::int64_t(q.arg2.value) * (q.arg1.type == Type::CharAddr ? 1 : 4); // 将常下标换算为字节偏移，累加到原地址上
            if (offset >= std::numeric_limits<int>::min() && offset <= std::numeric_limits<int>::max())
                addresses[q.result.value] = {addr.symbol,static_cast<int>(offset)};
        }
    }
    // 只在入口取址一次、随后立即读取的标量，可直接从调用者传来的位置取值。
    std::map<int,int> refs;
    for (const auto& q : code) if (q.op == Op::Addr) ++refs[q.arg1.value];
    std::size_t first = 0;
    while (first < code.size()) { // 入口连续的数组形参复制直接从实参位置取地址
        const auto& q = code[first];
        if (q.op != Op::Copy || q.arg1.kind != OperandKind::Symbol) break;
        for (std::size_t j = 0; j < function.parameters.size(); ++j) {
            if (function.parameters[j].symbolId != q.arg1.value) continue;
            incoming.emplace(first,j);
            usedParams.erase(q.arg1.value);
            break;
        }
        ++first;
    }
    for (std::size_t i = first; i + 1 < code.size(); i += 2) {
        const auto& addr = code[i];
        const auto& load = code[i+1];
        if (addr.op != Op::Addr || load.op != Op::Load || !same(addr.result,load.arg1) ||
            load.byteOffset || uses[addr.result.value] != 1 || refs[addr.arg1.value] != 1) break;
        for (std::size_t j = 0; j < function.parameters.size(); ++j) {
            const auto& param = function.parameters[j];
            if (param.symbolId != addr.arg1.value || (param.type != Type::Int && param.type != Type::Char))
                continue;
            incoming.emplace(i+1,j);
            usedParams.erase(param.symbolId); // 不再保留栈上的形参副本
            break;
        }
    }

    // 比较结果只供紧随其后的 Branch 使用时，无需单独保存布尔值
    for (std::size_t i = 1; i < code.size(); ++i) {
        const auto& q = code[i-1];
        if (code[i].op == Op::Branch && q.op >= Op::Eq && q.op <= Op::Ge &&
            same(q.result,code[i].arg1) && uses[q.result.value] == 1) comparisons.insert(i-1);
    }

    // 回边覆盖的块增加权重，优先给跨块和跨调用值分配全函数寄存器。
    std::map<int,int> weight;
    std::vector<int> depth(flow->blocks.size()+1); // 用差分记录每个块被多少条回边覆盖
    for (std::size_t b = 0; b < flow->blocks.size(); ++b) {
        for (auto s : flow->blocks[b].succ) if (s <= b) { ++depth[s]; --depth[b+1]; }
    }
    std::set<int> candidates; // 需要跨块或跨调用保存的临时值
    std::set<int> acrossCalls, localSymbols;
    for (const auto& obj : function.locals) localSymbols.insert(obj.symbolId);
    for (const auto& param : function.parameters) localSymbols.insert(param.symbolId);
    int args = static_cast<int>(function.parameters.size());
    std::map<std::pair<bool,int>,int> frequency; // 是否为除数、编号或常量值 → 循环内的使用权重
    int nesting = 0;
    for (std::size_t b = 0; b < flow->blocks.size(); ++b) {
        const auto& block = flow->blocks[b];
        nesting += depth[b];
        for (auto i = block.begin; i < block.end; ++i) {
            const auto& info = flow->instructions[i];
            const auto& q = code[i];
            if (q.op == Op::Call || q.op == Op::ReadString) { // 跨调用值仍然只能使用被调用者保存寄存器
                args = std::max(args,q.op == Op::Call ? q.arg2.value : 2);
                for (const auto& item : info.liveAfter) {
                    if (item.first.first == OperandKind::Temporary) acrossCalls.insert(item.first.second);
                }
            }
            if (nesting > 0) { // 只统计可能重复产生 li、la 的使用点
                const int cost = 1 << std::min(12,3*nesting);
                if ((q.op == Op::Div || q.op == Op::Mod) && immediate(q.arg2) && q.arg2.value > 1 &&
                    (q.arg2.value & (q.arg2.value-1)) && (!temporary(q.arg1) || !upper.count(q.arg1.value)))
                    frequency[{true,q.arg2.value}] += cost;
                for (auto a : {q.arg1,q.arg2}) {
                    if (!temporary(a) || !addresses.count(a.value)) continue;
                    const auto symbol = addresses.at(a.value).symbol;
                    if (!localSymbols.count(symbol)) frequency[{false,symbol}] += cost;
                }
            }
            for (auto [kind,id] : info.use) {
                if (kind == OperandKind::Temporary) weight[id] += 1 << std::min(12, 3*nesting); // 每多一层权重乘 8，最多按 4 层计算
            }
            if (i+1 == block.end || code[i].op == Op::Call || code[i].op == Op::ReadString) {
                for (const auto& item : info.liveAfter) {
                    const auto [kind,id] = item.first;
                    // 可重算的地址和本次调用刚产生的返回值无需跨本次边界保存
                    if (kind == OperandKind::Temporary && !addresses.count(id) &&
                        !(code[i].op == Op::Call && temporary(code[i].result) && code[i].result.value == id))
                        candidates.insert(id);
                }
            }
        }
    }

    // 定义与同时存活的其他候选值相互冲突。复制源若已死亡，可与目的值复用颜色。
    std::map<int,std::set<int>> conflicts; // 临时值编号 → 不能与它共用寄存器的其他临时值
    for (const auto& info : flow->instructions) {
        if (!info.def || info.def->first != OperandKind::Temporary) continue;
        const int id = info.def->second;
        if (!candidates.count(id)) continue;
        for (const auto& item : info.liveAfter) {
            const auto [kind,other] = item.first;
            if (kind != OperandKind::Temporary || other == id || !candidates.count(other)) continue;
            conflicts[id].insert(other);
            conflicts[other].insert(id);
        }
    }
    std::vector<int> order(candidates.begin(),candidates.end()); // 按使用权重从高到低依次着色
    std::stable_sort(order.begin(),order.end(),[&](int a,int b) { return weight[a] > weight[b]; });
    // 优先沿复制关系合并颜色，前提是已着色的邻居不占用该颜色。
    std::map<int,std::set<int>> copies;
    for (const auto& q : code) {
        if (q.op != Op::Copy || !temporary(q.arg1)) continue;
        copies[q.result.value].insert(q.arg1.value);
        copies[q.arg1.value].insert(q.result.value);
    }
    // $a0 与 $v0 留给系统调用和返回值，其他参数寄存器要同时避开入参和出参。
    scratch = 5 - std::clamp(args,1,4);
    for (int id : order) {
        bool taken[12]{}; // 与当前值冲突的邻居已占用的颜色
        if (acrossCalls.count(id)) std::fill_n(taken,scratch,true);
        for (int other : conflicts[id]) if (colors.count(other)) taken[colors.at(other)] = true;
        for (int other : copies[id]) {
            if (colors.count(other) && !taken[colors.at(other)]) { colors[id] = colors.at(other); break; }
        }
        if (colors.count(id)) continue;
        for (int color = 0; color < 8 + scratch; ++color) { // 没有可合并的复制时，选编号最小的空闲寄存器
            if (taken[color]) continue;
            colors[id] = color;
            saved = std::max(saved,color+1-scratch);
            break;
        }
    }

    // 临时值先着色，再用剩余的 $s 寄存器缓存循环常量，不挤占活跃变量。
    std::vector<std::pair<bool,int>> constants;
    for (const auto& item : frequency) constants.push_back(item.first);
    std::stable_sort(constants.begin(),constants.end(),[&](auto a,auto b) {
        return frequency.at(a) > frequency.at(b);
    });
    for (auto [divide,value] : constants) {
        if (saved == 8) break;
        if (divide) multipliers[value] = saved++;
        else bases[value] = saved++;
    }

    std::set<int> spills;
    // 池内同时至多六个值。只给跨边界的未着色值、可能发生替换的区间保留槽位。
    for (const auto& block : flow->blocks) {
        for (auto i = block.begin; i < block.end; ++i) {
            std::vector<int> live; // 本条指令后仍需由寄存器池或栈槽保存的值
            for (const auto& item : flow->instructions[i].liveAfter) {
                const auto [kind,id] = item.first;
                if (kind == OperandKind::Temporary && !colors.count(id) && !addresses.count(id)) live.push_back(id);
            }
            if (live.size() > 6 || i+1 == block.end || code[i].op == Op::Call || code[i].op == Op::ReadString)
                spills.insert(live.begin(),live.end());
        }
    }
    // 在基本块和调用边界切分未着色值的驻留区间，栈副本按活跃冲突着色。
    std::map<int,std::set<int>> overlap;
    for (const auto& info : flow->instructions) {
        if (!info.def || info.def->first != OperandKind::Temporary) continue;
        const int id = info.def->second;
        if (!spills.count(id)) continue;
        for (const auto& item : info.liveAfter) {
            const auto [kind,other] = item.first;
            if (kind == OperandKind::Temporary && id != other && spills.count(other)) {
                overlap[id].insert(other);
                overlap[other].insert(id);
            }
        }
    }
    for (int id : spills) {
        std::set<int> busy; // 与当前值同时活跃的其他值占用的栈槽
        for (int other : overlap[id]) if (spillSlots.count(other)) busy.insert(spillSlots.at(other));
        int slot = 0;
        while (busy.count(slot)) ++slot; // 复用第一个无冲突的槽位
        spillSlots[id] = slot;
    }
}

} // namespace mips
