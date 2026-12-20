#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <tuple>
#include <numeric>

namespace ir {
namespace {

bool movable(const Quad& q) { // 排除访存、调用和可能除零的运算
    if ((q.op == Op::Div || q.op == Op::Mod) && immediate(q.arg2) && q.arg2.value > 0)
        return true; // 正常量除数不会除零，也不会发生 INT_MIN / -1
    return q.op <= Op::IndexAddr && q.op != Op::Div && q.op != Op::Mod;
}

// 复制一次迭代，返回这次迭代结束时各 φ 对应的新值。
std::map<int, Operand> cloneIteration(SSA& graph, const SSABlock& header, int latch,
                                     const std::vector<Quad>& body, int input, SSABlock& dest) {
    std::map<int, Operand> rename; // 原临时值编号 → 本次迭代使用的新值
    for (const auto& phi : header.phis) rename[phi.result.value] = phi.inputs.at(input); // 从指定的入口边或回边取得本次迭代的初值
    auto replace = [&](Operand a) { return temporary(a) && rename.count(a.value) ? rename.at(a.value) : a; };
    for (auto q : body) {
        q.arg1 = replace(q.arg1);
        q.arg2 = replace(q.arg2);
        if (temporary(q.result)) {
            auto fresh = graph.temp(q.result.type); // 每份副本单独编号，保证临时值只定义一次
            rename[q.result.value] = fresh;
            q.result = fresh;
        }
        dest.code.push_back(q);
    }
    std::map<int, Operand> result;
    for (const auto& phi : header.phis) result[phi.result.value] = replace(phi.inputs.at(latch));
    return result;
}

// 把整数循环中的一次更新写成“旧值的线性组合 + 常量”，再用快速幂合并多次更新。
// 所有系数按模 2^32 运算，与 MIPS 的 addu、subu 和乘积低 32 位一致。
struct Transform {
    static constexpr int limit = 10;
    std::uint32_t row[limit][limit]{};

    Transform multiply(const Transform& right, int size) const {
        // 左侧每行给出一个结果，把它引用的输入依次换成右侧的对应行。
        Transform result;
        for (int i = 0; i < size; ++i) {
            for (int k = 0; k < size; ++k) {
                if (!row[i][k]) { // 该输入不参与计算
                    continue;
                }
                for (int j = 0; j < size; ++j)
                    result.row[i][j] += row[i][k] * right.row[k][j];
            }
        }
        return result;
    }
};

bool collapseLoop(SSA& graph, int h, int pre, int back, std::int64_t count) {
    auto& header = graph.blocks[h];
    const auto& body = graph.blocks[back].code;

    // 只处理固定次数、无访存和调用的整数递推。限制规模，避免展开成过长的表达式。
    if (count < 0 || header.phis.size() >= Transform::limit || body.size() > 48) {
        return false;
    }
    std::map<int,int> columns;
    std::vector<Operand> inputs{Operand::immediate(1)}; // 第 0 列表示常数项
    for (const auto& phi : header.phis) {
        if (phi.result.type != Type::Int) { // 字符截断与指针运算不能按普通整数合并
            return false;
        }
        columns[phi.result.value] = static_cast<int>(inputs.size());
        inputs.push_back(phi.inputs.at(pre));
    }
    std::set<int> internal{header.condition.value};
    for (const auto& q : body) {
        if (q.result.type != Type::Int || (q.op != Op::Add && q.op != Op::Sub &&
            q.op != Op::Mul && q.op != Op::Neg && q.op != Op::Copy)) {
            return false;
        }
        internal.insert(q.result.value);
    }

    // 为循环外的输入增加恒等行，例如每轮累加的运行时参数。
    auto registerInput = [&](Operand a) {
        if (!temporary(a) || columns.count(a.value) || internal.count(a.value)) return;
        columns[a.value] = static_cast<int>(inputs.size());
        inputs.push_back(a);
    };
    for (const auto& q : body) {
        registerInput(q.arg1);
        registerInput(q.arg2);
    }
    for (const auto& phi : header.phis) registerInput(phi.inputs.at(back));
    if (inputs.size() > Transform::limit) return false;

    // 顺序计算每个临时值的系数。两个变化量相乘时不再是线性组合。
    const int size = static_cast<int>(inputs.size());
    std::map<int,std::vector<std::uint32_t>> values;
    for (auto [id,col] : columns) {
        values[id].resize(size);
        values[id][col] = 1;
    }
    auto read = [&](Operand a) {
        if (immediate(a)) {
            std::vector<std::uint32_t> row(size);
            row[0] = static_cast<std::uint32_t>(a.value);
            return row;
        }
        if (temporary(a) && values.count(a.value)) return values.at(a.value);
        return std::vector<std::uint32_t>{};
    };
    for (const auto& q : body) {
        auto a = read(q.arg1);
        auto b = read(q.arg2);
        if (a.empty()) return false;
        if (q.op == Op::Neg) { // 各项系数同时取负
            for (auto& x : a) x = 0u - x;
        } else if (q.op == Op::Mul) { // 只接受常量倍数
            if (immediate(q.arg1)) std::swap(a,b);
            if (a.empty() || b.empty() || (!immediate(q.arg1) && !immediate(q.arg2))) return false;
            for (auto& x : a) x *= b[0];
        } else if (q.op != Op::Copy) { // 加减法按列合并
            if (b.empty()) return false;
            for (int j = 0; j < size; ++j) a[j] += q.op == Op::Add ? b[j] : 0u - b[j];
        }
        values[q.result.value] = std::move(a);
    }

    // 用回边传入的值构造一次迭代，再按迭代次数的二进制位累乘。
    Transform step, total;
    for (int i = 0; i < size; ++i) step.row[i][i] = total.row[i][i] = 1;
    for (const auto& phi : header.phis) {
        const auto row = read(phi.inputs.at(back));
        if (row.empty()) return false;
        std::copy(row.begin(),row.end(),step.row[columns.at(phi.result.value)]);
    }
    for (auto n = count; n; n >>= 1) {
        if (n & 1) total = step.multiply(total,size);
        if (n > 1) step = step.multiply(step,size);
    }

    // 常量在编译期合并，只为未知输入生成必要的乘加。所有结果先暂存，避免部分改写。
    std::vector<Quad> code;
    std::vector<Operand> results;
    int next = graph.nextTemp;
    auto literal = [](std::uint32_t x) {
        const auto n = x <= 0x7fffffffu ? std::int64_t(x) : std::int64_t(x) - (1LL << 32);
        return Operand::immediate(static_cast<int>(n));
    };
    auto emit = [&](Op op, Operand a, Operand b) {
        const auto r = Operand::temp(next++,Type::Int);
        code.push_back({op,a,b,r});
        return r;
    };
    for (const auto& phi : header.phis) {
        const auto& row = total.row[columns.at(phi.result.value)];
        Operand value;
        std::uint32_t constant = row[0];
        for (int j = 1; j < size; ++j) {
            if (!row[j]) continue;
            auto term = inputs[j];
            if (immediate(term)) {
                constant += row[j] * static_cast<std::uint32_t>(term.value);
                continue;
            }
            if (row[j] != 1) term = emit(Op::Mul,term,literal(row[j]));
            value = value.kind == OperandKind::None ? term : emit(Op::Add,value,term);
        }
        if (value.kind == OperandKind::None) value = literal(constant);
        else if (constant) value = emit(Op::Add,value,literal(constant));
        results.push_back(value);
    }
    if (code.size() > 32 || code.size() > count * (static_cast<std::int64_t>(body.size()) + 1)) return false;

    // 改写前置块到循环头的输入，保留循环头到出口的边，后续统一清理失效的回边。
    auto& entry = graph.blocks[pre].code;
    entry.insert(entry.end(),code.begin(),code.end());
    graph.nextTemp = next;
    for (std::size_t i = 0; i < results.size(); ++i) header.phis[i].inputs[pre] = results[i];
    header.condition = Operand::immediate(0);
    return true;
}

// 沿真实分支试算纯标量循环，只有从循环头正常退出时才更新入口值。
bool evaluateLoop(SSA& graph, const std::set<int>& loop, int h, int pre, int& budget) {
    auto& header = graph.blocks[h];
    if (!budget || !loop.count(header.taken) || header.next < 0 || loop.count(header.next)) return false;

    // 限定唯一出口。提前返回、跳出循环、访存和输入输出都保留在运行时。
    for (int b : loop) {
        const auto& block = graph.blocks[b];
        if (b != h && (!loop.count(block.next) || (block.taken >= 0 && !loop.count(block.taken))))
            return false;
        for (const auto& q : block.code) {
            if (q.op > Op::Ge || !temporary(q.result)) return false;
        }
    }
    for (const auto& phi : header.phis) if (!immediate(phi.inputs.at(pre))) return false;

    // 只在临时表中记录试算结果。每次进入块先读完全部 φ 输入，避免交换变量时相互覆盖。
    std::vector<Operand> values(graph.nextTemp), next;
    auto read = [&](Operand a) { return temporary(a) ? values[a.value] : a; };
    int from = pre, b = h;
    while (budget > 0) {
        const auto& block = graph.blocks[b];
        const auto cost = block.code.size() + block.phis.size() + 1;
        if (cost > static_cast<std::size_t>(budget)) return false;
        budget -= static_cast<int>(cost);

        next.clear();
        for (const auto& phi : block.phis) {
            const auto value = read(phi.inputs.at(from));
            if (!immediate(value)) return false;
            next.push_back(value);
        }
        for (std::size_t j = 0; j < next.size(); ++j) values[block.phis[j].result.value] = next[j];

        // 复用常量折叠的类型和异常检查，遇到运行时输入或潜在异常立即放弃。
        for (auto q : block.code) {
            const bool binary = q.arg2.kind != OperandKind::None;
            q.arg1 = read(q.arg1);
            q.arg2 = read(q.arg2);
            if (!immediate(q.arg1) || (binary && !immediate(q.arg2))) return false;
            const auto result = fold(q);
            if (!immediate(result)) return false;
            values[q.result.value] = result;
        }

        from = b;
        b = block.next;
        if (block.taken >= 0) { // 分支条件已知时只执行选中的路径
            const auto condition = read(block.condition);
            if (!immediate(condition)) return false;
            if (condition.value) b = block.taken;
        }
        if (b == header.next) { // 正常退出，保留循环头最后一次计算所需的全部输入
            for (auto& phi : header.phis) phi.inputs[pre] = values[phi.result.value];
            header.condition = Operand::immediate(0);
            return true;
        }
    }
    return false;
}

// 将每轮增量写成 first + k * step，k 从零开始。允许先更新计数器再累加。
bool collapseSums(SSA& graph, int h, int pre, int back, Operand start, const Quad& test, bool ascending) {
    auto& header = graph.blocks[h];
    const auto& code = graph.blocks[back].code;
    std::map<int,Quad> updates;
    std::set<int> varying{test.result.value};
    for (const auto& phi : header.phis) varying.insert(phi.result.value);
    for (const auto& q : code) {
        if (q.result.type != Type::Int || (q.op != Op::Add && q.op != Op::Sub && q.op != Op::Mul))
            return false;
        updates.emplace(q.result.value,q);
        varying.insert(q.result.value);
    }
    auto changes = [&](Operand a) { return temporary(a) && varying.count(a.value); };
    if (changes(test.arg2)) return false;

    // 试算期间只记录候选指令，遇到非线性递推时原图保持不变。
    std::vector<Quad> pending;
    int next = graph.nextTemp;
    const auto zero = Operand::immediate(0), one = Operand::immediate(1), two = Operand::immediate(2);
    auto emit = [&](Op op, Operand a, Operand b) {
        Quad q{op,a,b,Operand::temp(next,Type::Int)};
        const auto simplified = fold(q);
        if (simplified.kind != OperandKind::None) return simplified;
        pending.push_back(q);
        ++next;
        return q.result;
    };

    // 先找出独立更新的变量，如 i = i+1、j = j-x。其他累加器不能充当已知的等差数列。
    std::map<int,std::pair<Operand,Operand>> series;
    std::vector<Quad> steps;
    for (const auto& phi : header.phis) {
        const auto input = phi.inputs.at(back);
        if (phi.result.type != Type::Int || !temporary(input) || !updates.count(input.value)) return false;
        auto q = updates.at(input.value);
        if (q.op == Op::Add && same(q.arg2,phi.result)) std::swap(q.arg1,q.arg2);
        if (q.op == Op::Mul || !same(q.arg1,phi.result)) return false;
        if (!changes(q.arg2)) {
            const auto step = q.op == Op::Add ? q.arg2 : emit(Op::Sub,zero,q.arg2);
            series[phi.result.value] = {phi.inputs.at(pre),step};
        }
        steps.push_back(q);
    }

    // 顺序传播首项和公差。乘法至少有一侧的公差为零，才能保持一次关系。
    auto read = [&](Operand a) -> std::pair<Operand,Operand> {
        if (!changes(a)) return {a,zero};
        if (!series.count(a.value)) return {};
        return series.at(a.value);
    };
    for (const auto& q : code) {
        auto [a,da] = read(q.arg1);
        auto [b,db] = read(q.arg2);
        if (a.kind == OperandKind::None || b.kind == OperandKind::None) continue;
        if (q.op == Op::Mul) {
            if (!same(da,zero) && !same(db,zero)) continue;
            const auto delta = same(da,zero) ? emit(Op::Mul,db,a) : emit(Op::Mul,da,b);
            series[q.result.value] = {emit(Op::Mul,a,b),delta};
        } else {
            series[q.result.value] = {emit(q.op,a,b),emit(q.op,da,db)};
        }
    }

    // 单位步长下，不等于终点的循环按 32 位距离计数。含等号时多执行一次。
    const bool inclusive = test.op == Op::Le || test.op == Op::Ge;
    auto distance = ascending ? emit(Op::Sub,test.arg2,start) : emit(Op::Sub,start,test.arg2);
    if (inclusive) distance = emit(Op::Add,distance,one);
    const auto count = test.op == Op::Ne ? distance : emit(Op::Mul,emit(test.op,start,test.arg2),distance);
    Operand triangle;
    std::vector<Operand> results;
    for (std::size_t j = 0; j < steps.size(); ++j) {
        const auto [first,stride] = read(steps[j].arg2);
        if (first.kind == OperandKind::None) return false;
        auto delta = emit(Op::Mul,count,first);
        if (!same(stride,zero)) { // 累加等差数列，所有变量共用 n(n-1)/2
            if (triangle.kind == OperandKind::None) {
                auto half = emit(Op::Div,count,two);
                auto odd = emit(Op::Mod,count,two);
                const auto low = ascending ? start : test.arg2;
                if (test.op == Op::Ne || !immediate(low) || low.value < (inclusive ? 1 : 0)) {
                    // 次数可能超过 INT_MAX。把向零截断的有符号商还原为无符号右移一位的结果。
                    half = emit(Op::Sub,half,emit(Op::Lt,odd,zero));
                    odd = emit(Op::Sub,count,emit(Op::Mul,half,two));
                    const auto high = emit(Op::Mul,emit(Op::Lt,count,zero),Operand::immediate(std::numeric_limits<int>::min()));
                    half = emit(Op::Add,half,high);
                }
                triangle = emit(Op::Mul,half,emit(Op::Add,emit(Op::Sub,count,one),odd));
            }
            delta = emit(Op::Add,delta,emit(Op::Mul,triangle,stride));
        }
        results.push_back(emit(steps[j].op,header.phis[j].inputs.at(pre),delta));
    }

    // 若上界为 INT_MAX 且使用 <=，或下界为 INT_MIN 且使用 >=，原循环会回绕。
    // 保留一次原条件判断，正常退出时直接穿过，发生回绕时继续执行原循环。
    auto& entry = graph.blocks[pre].code;
    entry.insert(entry.end(),pending.begin(),pending.end());
    graph.nextTemp = next;
    for (std::size_t j = 0; j < results.size(); ++j) header.phis[j].inputs[pre] = results[j];
    if (!inclusive) header.condition = zero;
    return true;
}

// 统一为沿步长方向递增的距离，用 64 位计算，避免边界相减或取负溢出。
std::int64_t iterations(Op op, std::int64_t start, std::int64_t end, std::int64_t step) {
    if (!step) return -1;
    const auto distance = step > 0 ? end - start : start - end;
    const auto stride = step > 0 ? step : -step;
    std::int64_t count;
    if (op == Op::Ne) { // 不等式必须恰好走到终点
        if (distance < 0 || distance % stride) return -1;
        count = distance / stride;
    } else { // 方向不匹配时保留原循环
        if (step > 0 ? (op != Op::Lt && op != Op::Le) : (op != Op::Gt && op != Op::Ge)) return -1;
        const auto length = distance + (op == Op::Le || op == Op::Ge);
        count = length <= 0 ? 0 : (length + stride - 1) / stride;
    }

    // 最后一次更新发生回绕时，按数学整数推算的退出条件不再可靠。
    const auto last = start + count * step;
    if (last < std::numeric_limits<int>::min() || last > std::numeric_limits<int>::max()) return -1;
    return count;
}

// 循环体只改变计数器，其余变量相互轮换时，完整周期结束后每个变量回到原位。
bool skipPeriods(SSA& graph, int h, int pre, int back, Operand start, const Quad& test) {
    auto& header = graph.blocks[h];
    if (!immediate(start) || start.value != 0 || header.phis.size() < 2 ||
        header.phis.size() > 8 || graph.blocks[back].code.size() != 1) return false;

    // 要求非计数器变量形成置换。沿每个环统计长度，取最小公倍数。
    std::map<int,int> permutation;
    Phi* counter = nullptr;
    for (auto& phi : header.phis) {
        if (same(phi.result,test.arg1)) {
            counter = &phi;
            continue;
        }
        const auto next = phi.inputs.at(back);
        if (!temporary(next) || same(test.arg2,phi.result)) return false;
        permutation.emplace(phi.result.value,next.value);
    }
    if (!counter || same(test.arg1,test.arg2)) return false;
    int period = 1;
    for (const auto& item : permutation) {
        int id = item.first, length = 0;
        do {
            if (!permutation.count(id) || ++length > 8) return false;
            id = permutation.at(id);
        } while (id != item.first);
        period = std::lcm(period,length);
    }

    // 上界为负时计数器仍从零开始。原循环只执行不足一周期的部分。
    auto& code = graph.blocks[pre].code;
    auto positive = graph.temp(Type::Int), rest = graph.temp(Type::Int);
    auto full = graph.temp(Type::Int), begin = graph.temp(Type::Int);
    code.push_back({Op::Lt,start,test.arg2,positive});
    code.push_back({Op::Mod,test.arg2,Operand::immediate(period),rest});
    code.push_back({Op::Sub,test.arg2,rest,full});
    code.push_back({Op::Mul,positive,full,begin});
    counter->inputs[pre] = begin;
    return true;
}

// 运行时才知道次数的短循环，先按组执行，剩下不足一组的迭代仍走原循环。
void unrollDynamic(SSA& graph, int h, int pre, int back, Operand start, const Quad& test, std::int64_t step) {
    auto& tail = graph.blocks[h];
    const auto& code = graph.blocks[back].code;
    const bool up = step == 1 && test.op == Op::Lt;
    if (!up && !(step == -1 && test.op == Op::Gt)) return;
    if (code.empty() || code.size() > 12 || tail.phis.size() > 6) return;
    for (const auto& q : code) {
        if (q.op >= Op::Arg || same(q.result,test.arg2) || same(q.arg1,test.result) || same(q.arg2,test.result))
            return; // 不复制调用和输入输出，循环上界必须保持不变
    }
    for (const auto& phi : tail.phis) {
        if (same(phi.result,test.arg2) || same(phi.inputs.at(back),test.result)) return;
    }

    if (up && skipPeriods(graph,h,pre,back,start,test)) return;

    // 以本组最后一轮仍满足条件为准，先调整界限，避免计数器本身加减时溢出。
    const int factor = code.size() <= 3 ? 8 : 4;
    const int shift = up ? 1-factor : factor-1;
    auto& entry = graph.blocks[pre];
    Operand limit;
    if (immediate(test.arg2)) {
        const auto n = std::int64_t(test.arg2.value) + shift;
        if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) return;
        limit = Operand::immediate(static_cast<int>(n));
    } else { // 从零或正数向上走，负上界也不能因减法回绕而误进循环
        if (!up || !immediate(start) || start.value < 0) return;
        auto enough = graph.temp(Type::Int);
        auto adjusted = graph.temp(Type::Int);
        limit = graph.temp(Type::Int);
        entry.code.push_back({Op::Lt,Operand::immediate(factor-1),test.arg2,enough});
        entry.code.push_back({Op::Add,test.arg2,Operand::immediate(shift),adjusted});
        entry.code.push_back({Op::Mul,enough,adjusted,limit});
    }

    // 新循环头的 φ 接收原初值和一整组的结果。复制时用上一轮出口替换原 φ。
    const int bodyId = static_cast<int>(graph.blocks.size()), headId = bodyId+1;
    SSABlock body, head;
    Operand counter;
    for (auto& phi : tail.phis) {
        auto value = graph.temp(phi.result.type);
        head.phis.push_back({value,{{pre,phi.inputs.at(pre)}}});
        if (same(phi.result,test.arg1)) counter = value;
        phi.inputs.erase(pre);
        phi.inputs[headId] = value;
    }
    auto inputs = tail;
    for (int i = 0; i < factor; ++i) {
        const auto next = cloneIteration(graph,inputs,back,code,headId,body);
        for (auto& phi : inputs.phis) phi.inputs[headId] = next.at(phi.result.value);
    }
    for (std::size_t j = 0; j < head.phis.size(); ++j)
        head.phis[j].inputs[bodyId] = inputs.phis[j].inputs.at(headId);

    // 把判断放在组末，首次从入口跳到判断点。退出时把当前值交给原循环。
    entry.next = headId;
    body.next = headId;
    head.condition = graph.temp(Type::Int);
    head.code.push_back({test.op,counter,limit,head.condition});
    head.taken = bodyId;
    head.next = h;
    graph.blocks.push_back(std::move(body));
    graph.blocks.push_back(std::move(head));
}

// 从计数器推导下标的初值与步长，例如 a[i*n+j] 的首项为 i0*n+j，步长为 n。
bool reduceInduction(SSA& graph, int h, int pre, int back, const std::set<int>& loop,
                   const std::set<int>& inside) {
    auto& header = graph.blocks[h];
    auto& entry = graph.blocks[pre].code;
    auto invariant = [&](Operand a) { return !temporary(a) || !inside.count(a.value); };
    std::map<int,Quad> definitions;
    bool useful = false;
    for (int b : loop) {
        for (const auto& q : graph.blocks[b].code) {
            if (temporary(q.result)) definitions.emplace(q.result.value,q);
            if ((q.op == Op::IndexAddr && invariant(q.arg1) && !invariant(q.arg2)) ||
                (q.op == Op::Mul && invariant(q.arg1) != invariant(q.arg2))) useful = true;
        }
    }
    if (!useful) return false;

    // 只有回边每次都按固定增量更新的整数才作为基本归纳变量。
    std::map<int,std::pair<Operand,Operand>> series;
    const auto zero = Operand::immediate(0);
    auto emit = [&](Op op, Operand a, Operand b) {
        Quad q{op,a,b,Operand::temp(graph.nextTemp,Type::Int)};
        const auto value = fold(q);
        if (value.kind != OperandKind::None) return value;
        ++graph.nextTemp;
        entry.push_back(q);
        return q.result;
    };
    const auto begin = entry.size();
    const int firstTemp = graph.nextTemp;
    for (const auto& phi : header.phis) {
        const auto value = phi.inputs.at(back);
        if (phi.result.type != Type::Int || !temporary(value) || !definitions.count(value.value)) continue;
        auto q = definitions.at(value.value);
        if (q.op == Op::Add && same(q.arg2,phi.result)) std::swap(q.arg1,q.arg2);
        if ((q.op != Op::Add && q.op != Op::Sub) || !same(q.arg1,phi.result) || !invariant(q.arg2)) continue;
        series[phi.result.value] = {phi.inputs.at(pre),q.op == Op::Sub ? emit(Op::Sub,zero,q.arg2) : q.arg2};
    }

    // 沿整数表达式传递首项和步长。两个随循环变化的量相乘时不再线性。
    auto read = [&](Operand a) -> std::pair<Operand,Operand> {
        if (invariant(a)) return {a,zero};
        if (!series.count(a.value)) return {};
        return series.at(a.value);
    };
    std::set<int> scaled; // 含有乘法的归纳表达式
    auto isScaled = [&](Operand a) { return temporary(a) && scaled.count(a.value); };
    std::vector<Quad> advance;
    for (int b : loop) {
        for (auto& q : graph.blocks[b].code) {
            if (q.op == Op::IndexAddr && invariant(q.arg1) && temporary(q.arg2) && series.count(q.arg2.value)) {
                const auto [start,step] = series.at(q.arg2.value);
                if (advance.size() >= 3 || same(step,zero)) continue;

                // 起始地址只计算一次。动态步长在入口换成字节数，常量步长留给访存偏移合并。
                const auto initial = graph.temp(q.result.type);
                const auto pointer = graph.temp(q.result.type);
                const auto updated = graph.temp(q.result.type);
                entry.push_back({Op::IndexAddr,q.arg1,start,initial});
                header.phis.push_back({pointer,{{pre,initial},{back,updated}}});
                if (immediate(step)) {
                    advance.push_back({Op::IndexAddr,pointer,step,updated});
                } else {
                    const auto bytes = q.result.type == Type::IntAddr ? emit(Op::Mul,step,Operand::immediate(4)) : step;
                    advance.push_back({Op::Add,pointer,bytes,updated});
                }
                q = {Op::Copy,pointer,{},q.result};
                continue;
            }
            if (q.result.type != Type::Int || (q.op != Op::Add && q.op != Op::Sub && q.op != Op::Mul)) continue;
            const auto [a,da] = read(q.arg1);
            const auto [c,dc] = read(q.arg2);
            if (a.kind == OperandKind::None || c.kind == OperandKind::None) continue;
            if (q.op == Op::Mul) {
                if (!same(da,zero) && !same(dc,zero)) continue;
                const auto delta = same(da,zero) ? emit(Op::Mul,dc,a) : emit(Op::Mul,da,c);
                series[q.result.value] = {emit(Op::Mul,a,c),delta};
                scaled.insert(q.result.value);
            } else {
                series[q.result.value] = {emit(q.op,a,c),emit(q.op,da,dc)};
                if (isScaled(q.arg1) || isScaled(q.arg2)) scaled.insert(q.result.value);
            }
        }
    }

    // 对 i*k+b 只替换最终被使用的结果。地址计算已消除的中间乘积无需再占用寄存器。
    std::set<int> needed;
    for (int b : loop) {
        for (const auto& q : graph.blocks[b].code) {
            if (isScaled(q.result)) continue;
            for (auto a : {q.arg1,q.arg2}) if (isScaled(a)) needed.insert(a.value);
        }
    }
    for (int b : loop) {
        for (auto& q : graph.blocks[b].code) {
            if (advance.size() >= 4 || !temporary(q.result) || !needed.count(q.result.value)) continue;
            const auto [start,step] = series.at(q.result.value);
            if (same(step,zero)) continue;
            const auto current = graph.temp(Type::Int), updated = graph.temp(Type::Int);
            header.phis.push_back({current,{{pre,start},{back,updated}}});
            advance.push_back({Op::Add,current,step,updated});
            q = {Op::Copy,current,{},q.result};
        }
    }

    // 不成功时撤回试算。成功时只在回边起点推进一次，不在分支中重复推进。
    if (advance.empty()) {
        entry.resize(begin);
        graph.nextTemp = firstTemp;
        return false;
    }
    auto& latch = graph.blocks[back].code;
    latch.insert(latch.end(),advance.begin(),advance.end());
    return true;
}

void optimizeCounter(SSA& graph, int h, int pre, int back, bool expand) {
    auto& header = graph.blocks[h];
    auto& body = graph.blocks[back];
    if (header.taken != back || body.taken >= 0 || body.next != h || !body.phis.empty()) return;
    if (header.code.size() != 1) return;
    auto test = header.code.front();
    if (!same(test.result,header.condition) || test.op < Op::Ne || test.op > Op::Ge) return;

    // 比较两侧都可能是临时值，优先把循环头定义的计数器放到左侧。
    const bool leftCounter = std::any_of(header.phis.begin(),header.phis.end(),
        [&](const Phi& phi) { return same(phi.result,test.arg1); });
    if (!leftCounter) {
        std::swap(test.arg1,test.arg2);
        if (test.op == Op::Gt) test.op = Op::Lt;
        else if (test.op == Op::Lt) test.op = Op::Gt;
        else if (test.op == Op::Ge) test.op = Op::Le;
        else if (test.op == Op::Le) test.op = Op::Ge;
    }
    if (test.arg1.type != Type::Int) return;
    Operand start;
    std::int64_t step = 0;
    for (const auto& phi : header.phis) {
        if (!same(test.arg1,phi.result)) continue;
        for (const auto& q : body.code) {
            if (!same(q.result,phi.inputs.at(back)) || !same(q.arg1,phi.result) ||
                !immediate(q.arg2) || (q.op != Op::Add && q.op != Op::Sub)) continue;
            start = phi.inputs.at(pre);
            step = q.op == Op::Add ? q.arg2.value : -std::int64_t(q.arg2.value);
        }
    }
    if (!step) return;

    // 先从内到外消去可直接计算的循环，最后一轮才展开剩余循环。
    const bool fixed = immediate(start) && immediate(test.arg2);
    const auto count = fixed ? iterations(test.op,start.value,test.arg2.value,step) : -1;
    if (!expand) {
        if (count >= 0) {
            if (collapseLoop(graph,h,pre,back,count)) return;
        }
        if ((step == 1 && (test.op == Op::Lt || test.op == Op::Ne)) ||
            (step == -1 && (test.op == Op::Gt || test.op == Op::Ne))) {
            collapseSums(graph,h,pre,back,start,test,step > 0);
        }
        return;
    }

    // 含等号的动态循环需要保留原条件，只在最后一轮尝试，避免多次插入同一段计算。
    if (!fixed && ((step == 1 && test.op == Op::Le) || (step == -1 && test.op == Op::Ge)) &&
        collapseSums(graph,h,pre,back,start,test,step > 0)) return;

    if (!fixed) { // 运行时按组判断，保留原循环作为收尾
        unrollDynamic(graph,h,pre,back,start,test,step);
        return;
    }

    // 固定次数的短循环，奇数次先在入口剥离一次。
    if (body.code.size() > 24) return;
    if (count < 2) return;
    for (const auto& q : body.code) if (q.op >= Op::Arg) return;
    const auto original = body.code;
    if (count % 2) {
        const auto init = cloneIteration(graph, header, back, original, pre, graph.blocks[pre]);
        for (auto& phi : header.phis) phi.inputs[pre] = init.at(phi.result.value);
    }
    // 每轮翻倍时复制已经展开的循环体，按上一份的出口值连接下一份。
    const int factor = count >= 8 && count % 4 == 0 && original.size() <= 12 ? 4 : 2;
    for (int copies = 1; copies < factor; copies *= 2) {
        const auto previous = body.code;
        const auto next = cloneIteration(graph,header,back,previous,back,body);
        for (auto& phi : header.phis) phi.inputs[back] = next.at(phi.result.value);
    }
}

// 内层循环消失后，把只有一个入口的顺序块接回前驱，重新暴露外层的单块循环体。
void joinBlocks(std::vector<SSABlock>& blocks) {
    std::vector<int> incoming(blocks.size());
    for (const auto& block : blocks) {
        if (!block.reachable) continue;
        for (int to : {block.next,block.taken}) if (to >= 0) ++incoming[to];
    }

    // 保留块号和导出顺序，只合并无条件前进且不需要 φ 的边。
    for (int i = 1; i < static_cast<int>(blocks.size()); ++i) {
        auto& from = blocks[i];
        int adjacent = i + 1;
        while (from.reachable && from.taken < 0 && from.next > i && incoming[from.next] == 1) {
            const int j = from.next;
            while (adjacent < j && !blocks[adjacent].reachable) ++adjacent;
            if (adjacent != j) break; // 跨过其他活块会打乱循环体与出口的排列
            auto& to = blocks[j];
            if (!to.phis.empty()) break;
            from.code.insert(from.code.end(),to.code.begin(),to.code.end());
            from.condition = to.condition;
            from.taken = to.taken;
            from.next = to.next;
            to = {};

            // 后继的 φ 原来从 j 取值，现在改由 i 传入。
            for (int dst : {from.next,from.taken}) {
                if (dst < 0) continue;
                for (auto& phi : blocks[dst].phis) {
                    auto entry = phi.inputs.extract(j);
                    if (entry.empty()) continue;
                    entry.key() = i;
                    phi.inputs.insert(std::move(entry));
                }
            }
        }
    }
}

} // namespace

bool SSA::optimizeLoops(int& budget, bool expand, const std::set<int>& pure) {
    joinBlocks(blocks);
    bool changed = false;
    std::vector<std::tuple<int,int,int>> candidates;
    const Dominance dom(blocks);
    std::vector<std::set<int>> pred(blocks.size());
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        if (!blocks[b].reachable) continue;
        for (int to : {blocks[b].next,blocks[b].taken}) if (to >= 0) pred[to].insert(b);
    }
    for (int h = static_cast<int>(blocks.size())-1; h > 0; --h) {
        if (pred[h].size() != 2) continue;
        int pre = -1, back = -1; // 循环外的前驱、回边起点
        for (int p : pred[h]) {
            if (dom.dominates(h,p)) back = p; // 循环头支配该前驱，p → h 为回边
            else pre = p;
        }
        if (pre < 0 || back < 0 || back == h || blocks[pre].taken >= 0) continue;
        // 从回边起点逆向收集自然循环，遇到循环头停止
        std::set<int> loop{h,back};
        std::vector<int> pending{back};
        while (!pending.empty()) {
            int b = pending.back();
            pending.pop_back();
            for (int p : pred[b]) if (loop.insert(p).second) pending.push_back(p);
        }
        std::set<int> inside; // 循环内定义的临时值编号
        for (int b : loop) {
            for (const auto& phi : blocks[b].phis) inside.insert(phi.result.value);
            for (const auto& q : blocks[b].code) if (temporary(q.result)) inside.insert(q.result.value);
        }
        auto invariant = [&](Operand a) { return !temporary(a) || !inside.count(a.value); };
        // 只提前无内存读写且无异常的计算，允许循环一次也不执行。
        for (int b : loop) {
            auto& code = blocks[b].code;
            std::vector<Quad> retained;
            for (const auto& q : code) {
                if (movable(q) && invariant(q.arg1) && invariant(q.arg2)) {
                    blocks[pre].code.push_back(q);
                    inside.erase(q.result.value); // 后续依赖该结果的表达式也可能成为循环不变量
                } else retained.push_back(q);
            }
            code.swap(retained);
        }
        if (expand && reduceInduction(*this,h,pre,back,loop,inside)) changed = true;
        if (loop.size() == 2) {
            if (expand) candidates.emplace_back(h,pre,back);
            else optimizeCounter(*this,h,pre,back,false);
        }
        if (!expand && !immediate(blocks[h].condition)) evaluateLoop(*this,loop,h,pre,budget);
        if (immediate(blocks[h].condition)) changed = true;
    }
    // 删除已被指针递增替换的乘加链，再按实际大小决定展开倍数。
    if (expand && changed) simplify(pure);
    // 等所有循环完成支配关系分析后再追加基本块，避免沿失效的前驱表遍历。
    for (auto [h,pre,back] : candidates) {
        if (blocks[h].reachable && blocks[back].reachable && blocks[pre].next == h)
            optimizeCounter(*this,h,pre,back,true);
    }
    prune();
    return changed;
}

} // namespace ir
