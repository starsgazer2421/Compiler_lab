#include "IR/Optimizer/DataFlow.h"

#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace ir {
namespace {

std::unordered_map<int, int> findScalarAddresses(
    const Function& function, std::set<std::pair<OperandKind, int>>& entryValues) { // 找出可通过地址直接确定的局部标量和形参
    std::unordered_set<int> scalars;
    for (const auto& object : function.locals) {
        if (object.storage == Storage::Local && !object.arrayLength) scalars.insert(object.symbolId);
    }
    for (const auto& param : function.parameters) {
        if (param.type == Type::Int || param.type == Type::Char) scalars.insert(param.symbolId);
        else entryValues.emplace(OperandKind::Symbol, param.symbolId); // 数组形参只跟踪指针本身
    }

    std::unordered_map<int, int> addresses; // 地址临时值编号 → 标量符号编号
    for (const auto& q : function.instructions) {
        if (q.op == Op::Addr && scalars.count(q.arg1.value)) {
            addresses.emplace(q.result.value, q.arg1.value);
        }
    }

    // 同一对象可能多次取地址。只要其中一个地址逃逸，就排除整个对象。
    auto exclude = [&](const Operand& operand) {
        if (operand.kind != OperandKind::Temporary) return;
        const auto it = addresses.find(operand.value);
        if (it != addresses.end()) scalars.erase(it->second);
    };
    for (const auto& q : function.instructions) {
        if (q.op != Op::Load && q.op != Op::Store) exclude(q.arg1); // 只有 Load、Store 的第一个操作数可以直接使用该地址
        exclude(q.arg2);
    }
    for (auto it = addresses.begin(); it != addresses.end();) {
        if (!scalars.count(it->second)) it = addresses.erase(it);
        else ++it;
    }
    for (int symbol : scalars) entryValues.emplace(OperandKind::Symbol, symbol);
    return addresses;
}

void collectDefUse(const Quad& q,
                   const std::unordered_map<int, int>& addresses, 
                   InstructionFlow& info) { // 获取单条指令的 use/def
    auto use = [&](const Operand& operand) {
        if (operand.kind == OperandKind::Temporary || operand.kind == OperandKind::Symbol) {
            info.use.emplace(operand.kind, operand.value);
        }
    };
    // Addr 的对象名与 Call 的函数名不是对变量当前值的读取。
    // 实参由 Arg 使用，数组形参作为地址值参与 IndexAddr 等操作。
    if (q.op != Op::Addr && q.op != Op::Call) {
        use(q.arg1);
        use(q.arg2);
    }
    if (q.result.kind == OperandKind::Temporary) {
        info.def = std::pair<OperandKind, int>{OperandKind::Temporary, q.result.value};
    }

    if ((q.op == Op::Load || q.op == Op::Store) && q.arg1.kind == OperandKind::Temporary) {
        const auto it = addresses.find(q.arg1.value);
        if (it == addresses.end()) return;
        const std::pair<OperandKind, int> scalar{OperandKind::Symbol, it->second};
        if (q.op == Op::Load) info.use.insert(scalar);
        else info.def = scalar;
    }
}
void markReachable(const ControlFlowGraph& cfg, 
                   std::vector<BlockFlow>& blocks) { // 标记可达的基本块
    std::vector<std::size_t> pending{0};
    blocks[0].reachable = true;
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        for (auto next : cfg.blocks[id].succ) {
            if (blocks[next].reachable) continue;
            blocks[next].reachable = true;
            pending.push_back(next);
        }
    }
}

// 到达定义分析/活跃变量分析
template<class Update>
void solve(const ControlFlowGraph& cfg, const std::vector<BlockFlow>& blocks, bool forward, Update update) {
    std::deque<std::size_t> pending;
    std::vector<bool> queued(blocks.size()); // 是否已在工作队列中
    auto enqueue = [&](std::size_t id) {
        if (!blocks[id].reachable || queued[id]) return;
        pending.push_back(id);
        queued[id] = true;
    };
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        enqueue(forward ? i : blocks.size() - 1 - i);
    }
    while (!pending.empty()) {
        const auto id = pending.front();
        pending.pop_front();
        queued[id] = false;
        if (!update(id)) continue; // 传给相邻块的集合没有变化，无需继续传播
        const auto& block = cfg.blocks[id];
        for (auto next : forward ? block.succ : block.pred) enqueue(next); // 正向更新后继，逆向更新前驱
    }
}

void reachingDefinitions(const std::set<std::pair<OperandKind, int>>& entryValues,
                         const ControlFlowGraph& cfg, DataFlow& flow) {
    std::map<std::pair<OperandKind, int>, std::vector<std::size_t>> sites; // 变量 → 该变量的所有定义点编号
    auto define = [&](std::pair<OperandKind, int> value, std::optional<std::size_t> instruction) {
        sites[value].push_back(flow.definitions.size());
        flow.definitions.push_back({value, instruction});
    };
    for (const auto& value : entryValues) define(value, std::nullopt); // 入口定义没有对应的四元式
    const auto entryCount = flow.definitions.size();
    // 每个值只保留块内最后一个定义作为 GEN，sites 提供该值所有可被杀死的定义。
    std::vector<std::map<std::pair<OperandKind, int>, std::size_t>> gen(cfg.blocks.size());
    for (std::size_t id = 0; id < cfg.blocks.size(); ++id) {
        const auto& block = cfg.blocks[id];
        for (auto i = block.begin; i < block.end; ++i) {
            const auto& def = flow.instructions[i].def;
            if (!def) continue;
            gen[id][*def] = flow.definitions.size();
            define(*def, i);
        }
    }
    for (auto& block : flow.blocks) {
        block.reachIn.resize(flow.definitions.size());
        block.reachOut.resize(flow.definitions.size());
    }
    for (std::size_t i = 0; i < entryCount; ++i) flow.blocks[0].reachIn[i] = true;

    solve(cfg, flow.blocks, true, [&](std::size_t id) {
        auto& block = flow.blocks[id];
        // 到达集合从空集单调增长，入口即使有回边也保留函数入口定义。
        for (auto pred : cfg.blocks[id].pred) {
            const auto& out = flow.blocks[pred].reachOut;
            for (std::size_t i = 0; i < out.size(); ++i) {
                if (out[i]) block.reachIn[i] = true;
            }
        }
        auto out = block.reachIn; // OUT = GEN ∪ (IN − KILL)
        for (const auto& [value, last] : gen[id]) {
            for (auto site : sites.at(value)) out[site] = false;
            out[last] = true;
        }
        if (block.reachOut == out) return false;
        block.reachOut.swap(out);
        return true;
    });
}

void liveness(const ControlFlowGraph& cfg, DataFlow& flow) { // 活跃变量分析
    solve(cfg, flow.blocks, false, [&](std::size_t id) {
        auto& block = flow.blocks[id];
        for (auto succ : cfg.blocks[id].succ) { // OUT 为所有后继的 IN 的并集
            const auto& in = flow.blocks[succ].liveIn;
            block.liveOut.insert(in.begin(), in.end());
        }
        const auto oldSize = block.liveIn.size();
        block.liveIn.insert(block.use.begin(), block.use.end()); // IN = USE ∪ (OUT − DEF)
        for (const auto& value : block.liveOut) {
            if (!block.def.count(value)) block.liveIn.insert(value);
        }
        return block.liveIn.size() != oldSize;
    });

    for (std::size_t id = 0; id < cfg.blocks.size(); ++id) {
        const auto& block = cfg.blocks[id];
        std::map<std::pair<OperandKind, int>, std::optional<std::size_t>> live;
        // 从块出口向前扫描，跨块使用只记录活跃性
        for (const auto& value : flow.blocks[id].liveOut) live[value] = std::nullopt;
        for (auto i = block.end; i > block.begin;) {
            auto& info = flow.instructions[--i];
            info.liveAfter = live;
            // 先去掉新定义，再加入本条使用的旧值，兼容同一条指令先读后写。
            if (info.def) live.erase(*info.def);
            for (const auto& value : info.use) live[value] = i;
        }
    }
}

} // namespace

DataFlow::DataFlow(const Function& function, const ControlFlowGraph& cfg)
    : instructions(function.instructions.size()), blocks(cfg.blocks.size()) {
    if (blocks.empty()) return;

    std::set<std::pair<OperandKind, int>> entryValues; // 保存需要在函数入口建立定义的值
    const auto addresses = findScalarAddresses(function, entryValues); 

    // 遍历基本块
    for (std::size_t id = 0; id < blocks.size(); ++id) {
        auto& block = blocks[id]; // 基本块的数据流分析结果
        const auto& range = cfg.blocks[id]; // 基本块本身的内容

        // 遍历基本块内部每条四元式
        for (auto i = range.begin; i < range.end; ++i) {
            auto& info = instructions[i]; // 当前指令的分析结果
            collectDefUse(function.instructions[i], addresses, info); // 获取 use/def
            for (const auto& value : info.use) { // 计算基本块的 use
                if (!block.def.count(value)) block.use.insert(value);
            }
            if (info.def) block.def.insert(*info.def); // 计算基本块的 def
        }
    }

    // 全局分析
    markReachable(cfg, blocks); // 标记所有可达基本块
    reachingDefinitions(entryValues, cfg, *this); // 到达定义分析
    liveness(cfg, *this); // 活跃变量分析
}

} // namespace ir
