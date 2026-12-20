#include "IR/Optimizer/SSA.h"
#include "IR/Optimizer/DataFlow.h"

#include <algorithm>

namespace ir {

SSA::SSA(const Function& function) {
    const ControlFlowGraph cfg(function);
    const DataFlow flow(function, cfg);
    blocks.resize(cfg.blocks.size() + 1); // 为虚拟入口多留一个基本块
    if (cfg.blocks.empty()) return;
    for (const auto& q : function.instructions) {
        if (temporary(q.result)) nextTemp = std::max(nextTemp, q.result.value + 1);
    }

    // 每个活跃入口先建一个块参数，回边稍后补齐。单一来源的 φ 在传播时消去。
    std::map<int, Type> types; // 可提升的标量符号编号 → 类型
    for (const auto& local : function.locals) {
        // 入口就需要旧值的局部对象保留原有的内存读取
        if (!local.arrayLength && !flow.blocks.front().liveIn.count({OperandKind::Symbol, local.symbolId}))
            types[local.symbolId] = local.elementType;
    }
    blocks[0].next = 1; // 原流图的第 b 块对应 SSA 的第 b + 1 块
    std::vector<std::map<int, Operand>> versions(blocks.size()); // 各块中符号编号 → 当前版本，扫描结束后即为出口版本
    for (const auto& p : function.parameters) {
        if (p.type != Type::Int && p.type != Type::Char) continue;
        types[p.symbolId] = p.type;
        if (!flow.blocks.front().liveIn.count({OperandKind::Symbol, p.symbolId})) continue;
        auto addr = temp(p.type == Type::Int ? Type::IntAddr : Type::CharAddr); // 只在函数入口读取一次形参，循环回边跳过该块
        auto value = temp(p.type);
        blocks[0].code.push_back({Op::Addr, Operand::symbol(p.symbolId, addr.type), {}, addr});
        blocks[0].code.push_back({Op::Load, addr, {}, value});
        versions[0][p.symbolId] = value;
    }
    std::map<int, int> variables; // φ 结果编号 → 原标量符号编号
    for (std::size_t b = 0; b < cfg.blocks.size(); ++b) {
        if (!flow.blocks[b].reachable) continue;
        const auto& range = cfg.blocks[b];
        auto& block = blocks[b + 1];
        auto& current = versions[b + 1];
        for (const auto& [kind, symbol] : flow.blocks[b].liveIn) { // 只给入口活跃的标量建立 φ
            if (kind != OperandKind::Symbol || !types.count(symbol)) continue;
            const auto v = temp(types.at(symbol));
            variables[v.value] = symbol;
            block.phis.push_back({v, {}});
            current[symbol] = v;
        }
        for (auto i = range.begin; i < range.end; ++i) {
            auto q = function.instructions[i];
            const auto& info = flow.instructions[i];
            if (q.op == Op::Label || q.op == Op::Jump || q.op == Op::Branch) continue;
            // 仅替换 DataFlow 证明可精确跟踪的标量。地址本身由死值删除回收。
            if (q.op == Op::Store && info.def && types.count(info.def->second)) {
                const int symbol = info.def->second;
                const Type type = types.at(symbol);
                current[symbol] = temp(type); // 每次写入产生一个新版本
                q = {type == Type::Char ? Op::ToChar : Op::Copy, q.arg2, {}, current[symbol]}; // char 赋值仍需截断
            } else if (q.op == Op::Load) {
                for (const auto& [kind, symbol] : info.use) {
                    if (kind == OperandKind::Symbol && current.count(symbol))
                        q = {Op::Copy, current.at(symbol), {}, q.result}; // 读取最近一次写入的版本
                }
            }
            block.code.push_back(q);
        }
        // 根据块尾指令恢复后继关系
        const auto& last = function.instructions[range.end - 1];
        if (last.op == Op::Branch) {
            block.condition = last.arg1;
            block.taken = static_cast<int>(cfg.labelToBlock.at(last.result.value)) + 1;
        }
        if (last.op == Op::Jump) block.next = static_cast<int>(cfg.labelToBlock.at(last.result.value)) + 1;
        else if (last.op != Op::Return && b + 1 < cfg.blocks.size()) block.next = static_cast<int>(b + 2);
    }
    // 各块的出口版本均已确定，再沿控制流边补齐 φ 的输入
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        for (int dest : {blocks[b].next, blocks[b].taken}) {
            if (dest < 0) continue;
            for (auto& phi : blocks[dest].phis)
                phi.inputs[b] = versions[b].at(variables.at(phi.result.value));
        }
    }
    prune();
}

void SSA::prune() {
    for (auto& block : blocks) block.reachable = false;
    std::vector<int> pending{0};
    while (!pending.empty()) {
        int b = pending.back();
        pending.pop_back();
        auto& block = blocks[b];
        if (block.reachable) continue;
        block.reachable = true;
        if (immediate(block.condition) || block.taken == block.next) { // 条件已知或两条边指向同一块，只保留一个后继
            if (block.condition.value && immediate(block.condition)) block.next = block.taken;
            block.taken = -1;
            block.condition = {};
        }
        for (int to : {block.next, block.taken}) if (to >= 0) pending.push_back(to);
    }
    // 前驱不可达或原来的边已删除，φ 不再接收该路径的值
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        for (auto& phi : blocks[b].phis) {
            for (auto it = phi.inputs.begin(); it != phi.inputs.end();) {
                const auto& from = blocks[it->first];
                if (!from.reachable || (from.taken != b && from.next != b)) it = phi.inputs.erase(it);
                else ++it;
            }
        }
    }
}

namespace {
// 先发射目的值不再被其他复制读取的赋值。复制成环时先备份一个旧值。
std::vector<Quad> parallelCopies(SSA& graph, int from, int to) {
    std::vector<Quad> todo, result;
    for (const auto& phi : graph.blocks[to].phis) {
        auto input = phi.inputs.at(from);
        if (!same(input, phi.result)) todo.push_back({Op::Copy, input, {}, phi.result});
    }
    while (!todo.empty()) {
        auto it = std::find_if(todo.begin(), todo.end(), [&](const Quad& copy) {
            return std::none_of(todo.begin(), todo.end(), [&](const Quad& q) { return same(q.arg1, copy.result); });
        });
        if (it == todo.end()) {
            const auto old = todo.front().result;
            auto saved = graph.temp(old.type);
            result.push_back({Op::Copy, old, {}, saved});
            for (auto& q : todo) if (same(q.arg1, old)) q.arg1 = saved; // 后续读取旧值的复制统一改用备份
        } else {
            result.push_back(*it);
            todo.erase(it);
        }
    }
    return result;
}
}

void SSA::lower(Function& function) { // 消去 φ，按块号顺序导出四元式
    auto& out = function.instructions;
    out.clear();
    std::vector<Quad> edges; // 暂存条件跳转边上的复制，统一放到函数末尾
    int label = static_cast<int>(blocks.size());
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        const auto& block = blocks[b];
        if (!block.reachable) continue;
        out.push_back({Op::Label, {}, {}, Operand::label(b)});
        out.insert(out.end(), block.code.begin(), block.code.end());
        if (block.taken >= 0) {
            int target = block.taken;
            const auto copies = parallelCopies(*this, b, target);
            if (!copies.empty()) {
                // 拆分条件跳转的目标边，防止复制在另一条路径上执行。
                edges.push_back({Op::Label, {}, {}, Operand::label(label)});
                edges.insert(edges.end(), copies.begin(), copies.end());
                edges.push_back({Op::Jump, {}, {}, Operand::label(target)});
                target = label++;
            }
            out.push_back({Op::Branch, block.condition, {}, Operand::label(target)});
        }
        if (block.next >= 0) { // 顺序路径的复制直接放在条件跳转之后
            const auto copies = parallelCopies(*this, b, block.next);
            out.insert(out.end(), copies.begin(), copies.end());
            out.push_back({Op::Jump, {}, {}, Operand::label(block.next)});
        }
    }
    out.insert(out.end(), edges.begin(), edges.end());
    simplifyJumps(function);
    // 不再取址的局部对象无需分配栈空间
    std::set<int> used;
    for (const auto& q : out) if (q.op == Op::Addr) used.insert(q.arg1.value);
    auto& locals = function.locals;
    locals.erase(std::remove_if(locals.begin(), locals.end(), [&](const Object& obj) {
        return !used.count(obj.symbolId);
    }), locals.end());
}

// 跳转穿透、删除无引用标签和顺序跳转。同步清理穿透后失去前驱的跳板。
void simplifyJumps(Function& function) {
    auto& code = function.instructions;
    for (int pass = 0; pass < 6; ++pass) {
        std::map<int, int> redirect; // 原标签 → 可直接到达的标签
        for (std::size_t i = 1; i < code.size(); ++i) {
            if (code[i-1].op == Op::Label && (code[i].op == Op::Label || code[i].op == Op::Jump))
                redirect[code[i-1].result.value] = code[i].result.value;
        }
        std::set<int> labels;
        for (auto& q : code) {
            if (q.op != Op::Branch && q.op != Op::Jump) continue;
            std::set<int> seen; // 防止跳转链成环
            while (redirect.count(q.result.value) && seen.insert(q.result.value).second)
                q.result.value = redirect.at(q.result.value);
            labels.insert(q.result.value);
        }
        std::vector<Quad> kept;
        bool dead = false;
        for (std::size_t i = 0; i < code.size(); ++i) {
            const auto& q = code[i];
            if (q.op == Op::Label) {
                if (!labels.count(q.result.value)) continue;
                dead = false;
            }
            if (dead) continue;
            if (q.op == Op::Jump && i+1 < code.size() && code[i+1].op == Op::Label &&
                same(q.result, code[i+1].result)) continue;
            kept.push_back(q);
            dead = q.op == Op::Jump || q.op == Op::Return; // 跳转或返回后，直到下一个被引用的标签前都不可达
        }
        if (kept.size() == code.size()) break;
        code.swap(kept);
    }
}

} // namespace ir
