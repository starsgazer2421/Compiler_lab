#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <tuple>

namespace ir {

Operand fold(const Quad& q) { // 常量折叠与代数化简，无法化简时返回空操作数
    const auto a = q.arg1, b = q.arg2;
    const auto type = q.result.type;
    auto number = [type](std::int64_t n) {
        if (type == Type::Char) n = static_cast<unsigned>(n) & 255u; // char 只保留低 8 位
        if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) return Operand{};
        return Operand::immediate(static_cast<int>(n), type);
    };
    if ((q.op == Op::Copy || q.op == Op::ToInt || q.op == Op::ToChar) && type == a.type) return a;
    if (immediate(a)) {
        const std::int64_t x = a.value, y = b.value; // 用 64 位整数计算，再检查结果能否放回目标类型
        switch (q.op) {
            case Op::Copy: case Op::ToInt: case Op::ToChar: return number(x);
            case Op::Not: return number(!x);
            case Op::Neg: return number(-x);
            default: break;
        }
        if (immediate(b)) {
            switch (q.op) {
                case Op::Add: return number(x + y);
                case Op::Sub: return number(x - y);
                case Op::Mul: return number(x * y);
                case Op::Div: case Op::Mod:
                    if (!y || (x == std::numeric_limits<int>::min() && y == -1)) return {}; // 除零和有符号除法溢出保留原指令
                    return number(q.op == Op::Div ? x / y : x % y);
                case Op::Eq: return number(x == y);
                case Op::Ne: return number(x != y);
                case Op::Lt: return number(x < y);
                case Op::Gt: return number(x > y);
                case Op::Le: return number(x <= y);
                case Op::Ge: return number(x >= y);
                default: break;
            }
        }
    }
    if (immediate(b) && a.type == type) { // 右操作数为常量时消去加减 0、乘除 1 等运算
        if ((q.op == Op::Add || q.op == Op::Sub) && !b.value) return a;
        if ((q.op == Op::Div || q.op == Op::Mul) && b.value == 1) return a;
        if (q.op == Op::Mod && b.value == 1) return number(0);
    }
    if (q.op == Op::Mul && ((immediate(a) && !a.value) || (immediate(b) && !b.value))) return number(0);
    if (same(a,b)) { // 两个操作数相同，可直接确定差值和比较结果
        if (q.op == Op::Sub || q.op == Op::Ne || q.op == Op::Lt || q.op == Op::Gt) return number(0);
        if (q.op == Op::Eq || q.op == Op::Le || q.op == Op::Ge) return number(1);
    }
    return {};
}

namespace {

// SCCP 的三态分别用 None、Immediate 和原临时值表示。只在值或可执行边发生变化时调度使用块。
void propagate(SSA& graph) {
    auto& blocks = graph.blocks;
    std::vector<Operand> state(graph.nextTemp); // 临时值编号 → 未确定、常量或非常量
    std::vector<std::set<int>> users(graph.nextTemp), edges(blocks.size()); // 使用该值的块、各块已确定可执行的出边
    std::vector<bool> active(blocks.size()), queued(blocks.size());
    std::deque<int> pending;
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        auto use = [&](Operand a) { if (temporary(a)) users[a.value].insert(b); };
        for (const auto& phi : blocks[b].phis) for (const auto& item : phi.inputs) use(item.second);
        for (const auto& q : blocks[b].code) { use(q.arg1); use(q.arg2); }
        use(blocks[b].condition);
    }
    auto push = [&](int b) {
        if (active[b] && !queued[b]) { queued[b] = true; pending.push_back(b); }
    };
    auto value = [&](Operand a) { return temporary(a) ? state[a.value] : a; };
    auto merge = [](Operand a, Operand b, Operand dest) { // 合并两条路径上的取值
        if (a.kind == OperandKind::None) return b;
        if (b.kind == OperandKind::None || same(a,b)) return a;
        return dest; // 两个已知值不同，不能再认定为常量
    };
    auto update = [&](Operand dest, Operand v) {
        auto& current = state[dest.value];
        v = merge(current, v, dest);
        if (same(current, v)) return;
        current = v;
        for (int b : users[dest.value]) push(b); // 只重新分析使用了该值的活跃块
    };
    active[0] = true;
    push(0);
    while (!pending.empty()) {
        const int b = pending.front();
        pending.pop_front();
        queued[b] = false;
        const auto& block = blocks[b];
        for (const auto& phi : block.phis) {
            Operand v;
            for (auto [pred, input] : phi.inputs) {
                if (edges[pred].count(b)) v = merge(v, value(input), phi.result); // φ 只合并可执行边上的输入
            }
            update(phi.result, immediate(v) || v.kind == OperandKind::None ? v : phi.result);
        }
        for (auto q : block.code) {
            if (!temporary(q.result)) continue;
            if (q.op <= Op::Ge) {
                const bool binary = q.arg2.kind != OperandKind::None;
                q.arg1 = value(q.arg1);
                q.arg2 = value(q.arg2);
                if (q.arg1.kind == OperandKind::None || (binary && q.arg2.kind == OperandKind::None)) continue; // 操作数尚未确定，等其状态更新后再计算
                auto v = fold(q);
                if (immediate(v)) { update(q.result,v); continue; }
            }
            update(q.result,q.result);
        }
        auto visit = [&](int dest) {
            if (dest >= 0 && edges[b].insert(dest).second) { active[dest] = true; push(dest); }
        };
        // 条件为常量时只走一条边，非常量时走两条边，未确定时暂缓
        const auto cond = value(block.condition);
        if (block.taken < 0) visit(block.next);
        else if (immediate(cond)) visit(cond.value ? block.taken : block.next);
        else if (cond.kind != OperandKind::None) { visit(block.next); visit(block.taken); }
    }
    // 状态稳定后统一替换常量，避免过早改写循环中的值
    auto replace = [&](Operand& a) { if (temporary(a) && immediate(state[a.value])) a = state[a.value]; };
    for (auto& block : blocks) {
        for (auto& phi : block.phis) for (auto& item : phi.inputs) replace(item.second);
        for (auto& q : block.code) { replace(q.arg1); replace(q.arg2); }
        replace(block.condition);
    }
    graph.prune();
}

bool pureExpression(const Quad& q) {
    return q.op <= Op::IndexAddr;
}

void removeDead(SSA& graph) {
    // 从副作用和分支条件反向标记，连同没有外部使用的 φ 环一起删除。
    std::vector<std::vector<Operand>> dependencies(graph.nextTemp); // 临时值编号 → 计算该值所需的操作数
    std::vector<bool> live(graph.nextTemp);
    std::vector<int> pending;
    auto mark = [&](Operand a) {
        if (temporary(a) && !live[a.value]) { live[a.value] = true; pending.push_back(a.value); }
    };
    for (const auto& block : graph.blocks) {
        if (!block.reachable) continue;
        mark(block.condition);
        for (const auto& phi : block.phis)
            for (const auto& item : phi.inputs) dependencies[phi.result.value].push_back(item.second);
        for (const auto& q : block.code) {
            if (temporary(q.result)) dependencies[q.result.value] = {q.arg1, q.arg2};
            // 保留有副作用的指令及不能排除除零的运算
            if (!pureExpression(q) || ((q.op == Op::Div || q.op == Op::Mod) &&
                (!immediate(q.arg2) || q.arg2.value == 0))) {
                mark(q.arg1); mark(q.arg2); mark(q.result);
            }
        }
    }
    while (!pending.empty()) {
        const int v = pending.back();
        pending.pop_back();
        for (const auto& a : dependencies[v]) mark(a);
    }
    for (auto& block : graph.blocks) {
        auto& phis = block.phis;
        phis.erase(std::remove_if(phis.begin(), phis.end(), [&](const Phi& p) {
            return !live[p.result.value];
        }), phis.end());
        auto& code = block.code;
        code.erase(std::remove_if(code.begin(), code.end(), [&](const Quad& q) {
            return temporary(q.result) && !live[q.result.value];
        }), code.end());
    }
}

auto key(Operand a) { return std::make_tuple(a.kind, a.type, a.value); }

struct Expression { // 由操作符、结果类型和两个操作数共同区分表达式
    Op op;
    Type type;
    Operand a, b;
    auto tuple() const { return std::make_tuple(op, type, key(a), key(b)); }
    bool operator<(const Expression& other) const { return tuple() < other.tuple(); }
};

// 局部 DAG 与支配树 GVN 共用表达式键。内存转发只跨过可证明无关的写入。
void numberValues(SSA& graph, const std::set<int>& pure) {
    auto& blocks = graph.blocks;
    const Dominance dom(blocks);
    std::vector<Operand> alias(graph.nextTemp); // 临时值编号 → 可替代它的操作数
    auto resolve = [&](Operand a) {
        while (temporary(a) && alias[a.value].kind != OperandKind::None) a = alias[a.value]; // 沿复制链找到最终使用的值
        return a;
    };
    std::map<Expression, std::vector<std::pair<int,Operand>>> expressions; // 表达式 → 已计算该表达式的块号及结果
    std::map<int,int> base; // 地址临时值编号 → 基址对应的符号编号
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        auto& block = blocks[b];
        if (!block.reachable) continue;
        // 忽略 φ 对自身的引用，其余输入相同时直接用该值替换
        for (auto& phi : block.phis) {
            Operand v;
            for (auto& item : phi.inputs) {
                const auto a = resolve(item.second);
                if (same(a, phi.result)) continue;
                if (v.kind != OperandKind::None && !same(v,a)) { v = {}; break; }
                v = a;
            }
            if (v.kind != OperandKind::None) alias[phi.result.value] = v;
        }
        std::map<std::pair<int,int>,Operand> quotients; // (被除数编号, 常量除数) → 块内已算出的商
        std::map<int,Quad> offsets; // 块内临时值 → 带常量增量的加法或下标寻址
        std::map<int,Operand> memory; // 块内已知的地址编号 → 内存值
        std::map<std::vector<decltype(key(Operand{}))>, Operand> calls;
        std::vector<Quad> output;
        for (auto q : block.code) {
            q.arg1 = resolve(q.arg1);
            q.arg2 = resolve(q.arg2);
            const auto a = q.arg1, r = q.result;
            if (q.op == Op::Call && pure.count(a.value) && temporary(r)) {
                std::vector<decltype(key(a))> signature{key(a)}; // 函数和有序实参共同确定一次纯函数调用
                auto begin = output.size() - q.arg2.value;
                for (auto i = begin; i < output.size(); ++i) signature.push_back(key(output[i].arg1));
                if (calls.count(signature)) {
                    alias[r.value] = calls.at(signature);
                    output.resize(begin); // 复用返回值，同时删去本次调用的 Arg
                    continue;
                }
                calls.emplace(signature, r);
            }
            if ((q.op == Op::Call && !pure.count(a.value)) || q.op == Op::ReadString) memory.clear();
            if (q.op == Op::Store) {
                // 局部及静态对象的不同符号不重叠。数组形参可能与任意数组重叠。
                for (auto it = memory.begin(); it != memory.end();) {
                    if (!temporary(a) || !base.count(a.value) || !base.count(it->first) ||
                        base.at(a.value) == base.at(it->first)) it = memory.erase(it);
                    else ++it;
                }
                // 写入 char 时可能发生截断，只记录已经是 char 的值
                if (temporary(a) && (a.type != Type::CharAddr || q.arg2.type == Type::Char))
                    memory[a.value] = q.arg2;
            }
            if (q.op == Op::Load && temporary(a)) {
                if (memory.count(a.value) && memory.at(a.value).type == r.type) {
                    alias[r.value] = memory.at(a.value);
                    continue;
                }
                memory[a.value] = r;
            }
            // 同一基本块已有商时，通过 x - (x / d) * d 求余，避免再次计算商。
            if (temporary(a) && immediate(q.arg2) && q.arg2.value > 1 && r.type == Type::Int) {
                const auto key = std::make_pair(a.value,q.arg2.value);
                if (q.op == Op::Div) quotients[key] = r;
                if (q.op == Op::Mod && quotients.count(key)) {
                    const auto product = graph.temp(Type::Int);
                    alias.resize(graph.nextTemp);
                    output.push_back({Op::Mul,resolve(quotients.at(key)),q.arg2,product});
                    q = {Op::Sub,a,product,r};
                }
            }
            if (pureExpression(q)) {
                // 可交换运算统一操作数顺序，常量尽量放在右侧
                if ((q.op == Op::Add || q.op == Op::Mul || q.op == Op::Eq || q.op == Op::Ne) &&
                    (immediate(q.arg1) || (!immediate(q.arg2) && key(q.arg2) < key(q.arg1))))
                    std::swap(q.arg1, q.arg2);

                // 合并展开后连续的常量增量，直接以原计数器或指针为基准计算。
                if ((q.op == Op::IndexAddr || (q.op == Op::Add && r.type == Type::Int)) &&
                    temporary(q.arg1) && immediate(q.arg2) && offsets.count(q.arg1.value)) {
                    const auto& prior = offsets.at(q.arg1.value);
                    const auto sum = std::int64_t(prior.arg2.value) + q.arg2.value;
                    if (prior.op == q.op && prior.result.type == r.type &&
                        sum >= std::numeric_limits<int>::min() && sum <= std::numeric_limits<int>::max()) {
                        q.arg1 = prior.arg1;
                        q.arg2 = Operand::immediate(static_cast<int>(sum));
                    }
                }
                auto v = fold(q);
                if (v.kind != OperandKind::None) { alias[r.value] = v; continue; }
                auto& existing = expressions[{q.op, r.type, q.arg1, q.arg2}];
                for (auto it = existing.rbegin(); it != existing.rend(); ++it) {
                    if (dom.dominates(it->first,b)) { v = it->second; break; } // 只有支配当前块的计算结果才在所有路径上可用
                }
                if (temporary(v)) { alias[r.value] = v; continue; }
                existing.emplace_back(b,r);
                if ((q.op == Op::Add || q.op == Op::IndexAddr) && immediate(q.arg2))
                    offsets.emplace(r.value,q);
                if (q.op == Op::Addr) base[r.value] = a.value;
                if (q.op == Op::IndexAddr && temporary(a) && base.count(a.value)) base[r.value] = base.at(a.value);
            }
            output.push_back(q);
        }
        block.code.swap(output);
    }
    // 回边上的定义可能较晚才处理，再统一替换一次
    for (auto& block : blocks) {
        for (auto& phi : block.phis) for (auto& item : phi.inputs) item.second = resolve(item.second);
        for (auto& q : block.code) { q.arg1 = resolve(q.arg1); q.arg2 = resolve(q.arg2); }
        block.condition = resolve(block.condition);
    }
    graph.prune();
    removeDead(graph);
}
} // namespace

// 在最后一次值编号后合并地址，避免不同偏移的读取被当成同一表达式。
void SSA::foldOffsets() {
    std::map<int,Quad> indexed;
    for (const auto& block : blocks) {
        if (!block.reachable) continue;
        for (const auto& q : block.code) {
            if (q.op == Op::IndexAddr && immediate(q.arg2) && q.arg1.type == q.result.type)
                indexed.emplace(q.result.value,q);
        }
    }
    if (indexed.empty()) return;

    // MIPS 的访存指令支持 16 位有符号偏移，超过范围时仍单独计算地址。
    for (auto& block : blocks) {
        if (!block.reachable) continue;
        for (auto& q : block.code) {
            if ((q.op != Op::Load && q.op != Op::Store) || !temporary(q.arg1)) continue;
            const auto it = indexed.find(q.arg1.value);
            if (it == indexed.end()) continue;
            const auto& addr = it->second;
            const auto bytes = std::int64_t(addr.arg2.value) * (addr.arg1.type == Type::IntAddr ? 4 : 1);
            if (bytes < -32768 || bytes > 32767) continue;
            q.arg1 = addr.arg1;
            q.byteOffset = static_cast<int>(bytes);
        }
    }

    // 只有所有使用点都已改写时，原来的地址计算才会被删除。
    removeDead(*this);
}

void SSA::simplify(const std::set<int>& pure) {
    propagate(*this);
    numberValues(*this, pure);
    propagate(*this); // 首轮消去复制和冗余计算后，可能出现新的常量
    numberValues(*this, pure);
}

} // namespace ir
