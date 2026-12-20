#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <deque>

namespace ir {
namespace {

struct Location {
    int object; // 对象的符号编号
    int index; // 元素下标，标量取 0
    bool operator<(const Location& other) const {
        return std::tie(object,index) < std::tie(other.object,other.index);
    }
};

// 用符号与常下标标识精确位置。无法证明来源的指针（特别是数组形参）保守处理。
std::map<int,Location> locations(const SSA& graph) {
    std::map<int,Location> addresses;
    for (const auto& block : graph.blocks) {
        if (!block.reachable) continue;
        for (const auto& q : block.code) {
            if (q.op == Op::Addr) addresses.emplace(q.result.value,Location{q.arg1.value,0});
            if (q.op == Op::IndexAddr && temporary(q.arg1) && immediate(q.arg2) && addresses.count(q.arg1.value)) {
                auto loc = addresses.at(q.arg1.value);
                if (loc.index == 0) addresses.emplace(q.result.value,Location{loc.object,q.arg2.value});
            }
        }
    }
    return addresses;
}

} // namespace

// 只折叠整个模块内所有取址都直接用于读取的静态标量，例如常用的模数。
// 先扫描所有函数再替换，不能把其他函数写过的全局值当作常量。
void foldReadOnlyGlobals(Module& module) {
    std::map<int,Operand> constants;
    for (const auto& obj : module.staticObjects) {
        if (obj.arrayLength) continue;
        int value = obj.initVals.empty() ? 0 : obj.initVals.front(); // 未显式初始化的静态标量初值为 0
        if (obj.elementType == Type::Char) value = static_cast<unsigned>(value) & 255u;
        constants[obj.symbolId] = Operand::immediate(value,obj.elementType);
    }
    if (constants.empty()) return;
    for (const auto& f : module.functions) {
        std::map<int,int> addresses;
        for (const auto& q : f.instructions) {
            if (q.op == Op::Addr) addresses[q.result.value] = q.arg1.value;
            if (q.op != Op::Load && temporary(q.arg1) && addresses.count(q.arg1.value))
                constants.erase(addresses.at(q.arg1.value));
            if (temporary(q.arg2) && addresses.count(q.arg2.value)) constants.erase(addresses.at(q.arg2.value));
        }
    }
    for (auto& f : module.functions) {
        std::map<int,Operand> loads; // 只读标量的地址临时值编号 → 初值
        for (auto& q : f.instructions) {
            if (q.op == Op::Addr && constants.count(q.arg1.value)) loads[q.result.value] = constants.at(q.arg1.value);
            if (q.op == Op::Load && temporary(q.arg1) && loads.count(q.arg1.value))
                q = {Op::Copy, loads.at(q.arg1.value), {}, q.result};
        }
    }
}

// 为可区分的地址建立稀疏内存版本。汇合只保留每条路径上完全相同的 SSA 值。
// 循环回边在前驱状态可用后参与汇合，收敛前不修改任何读取。
void SSA::forwardMemory(const std::set<int>& pure) {
    const auto addresses = locations(*this);
    if (addresses.empty()) return;
    std::vector<std::vector<int>> pred(blocks.size());
    std::deque<int> queue;
    std::vector<bool> queued(blocks.size()), ready(blocks.size()); // 是否已入队、是否已计算过出口状态
    std::vector<std::map<Location,Operand>> output(blocks.size()); // 各块出口处已知的内存位置 → SSA 值
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        if (!blocks[b].reachable) continue;
        for (int to : {blocks[b].next,blocks[b].taken}) if (to >= 0) pred[to].push_back(b);
    }

    auto transfer = [&](int b, bool rewrite) { // 分析时只求出口状态，收敛后再改写指令
        std::map<Location,Operand> memory;
        bool first = true;
        for (int p : pred[b]) {
            if (!ready[p]) continue;
            if (first) { memory = output[p]; first = false; continue; } // 用第一个已有结果的前驱初始化，再与其他前驱取交集
            for (auto it = memory.begin(); it != memory.end();) {
                auto other = output[p].find(it->first);
                if (other == output[p].end() || !same(it->second,other->second)) it = memory.erase(it);
                else ++it;
            }
        }
        std::map<Location,std::size_t> stores; // 块内尚未被读取的位置 → 最近一次写入的指令下标
        std::set<std::size_t> dead; // 被后续写入覆盖的指令下标
        auto& code = blocks[b].code;
        for (std::size_t i = 0; i < code.size(); ++i) {
            auto& q = code[i];
            if (q.op == Op::ReadString || (q.op == Op::Call && !pure.count(q.arg1.value))) {
                memory.clear();
                stores.clear();
            }
            if (q.op == Op::PrintString) stores.clear(); // 输出字符串可能读取之前写入的字符
            if (q.op != Op::Load && q.op != Op::Store) continue;
            if (!temporary(q.arg1) || !addresses.count(q.arg1.value)) { // 地址来源不明，无法排除与已记录的位置重叠
                if (q.op == Op::Store) memory.clear();
                stores.clear();
                continue;
            }
            const auto loc = addresses.at(q.arg1.value);
            if (q.op == Op::Load) {
                stores.erase(loc); // 该位置已被读取，不能再直接删除之前的写入
                auto old = memory.find(loc);
                if (old != memory.end() && old->second.type == q.result.type) {
                    if (rewrite) q = {Op::Copy, old->second, {}, q.result};
                } else memory[loc] = q.result;
            } else {
                if (stores.count(loc)) dead.insert(stores.at(loc)); // 两次写入之间没有读取，前一次写入无效
                stores[loc] = i;
                if (q.arg1.type == Type::CharAddr && q.arg2.type != Type::Char) memory.erase(loc); // 写入时发生截断，不能直接转发原值
                else memory[loc] = q.arg2;
            }
        }
        if (rewrite && !dead.empty()) {
            std::vector<Quad> kept;
            for (std::size_t i = 0; i < code.size(); ++i) if (!dead.count(i)) kept.push_back(code[i]);
            code.swap(kept);
        }
        return memory;
    };
    queue.push_back(0);
    while (!queue.empty()) {
        const int b = queue.front();
        queue.pop_front();
        queued[b] = false;
        auto next = transfer(b,false);
        bool changed = !ready[b] || output[b].size() != next.size(); // 首次求出空集也要通知后继
        if (!changed) {
            for (const auto& [loc,value] : next) {
                auto it = output[b].find(loc);
                if (it == output[b].end() || !same(value,it->second)) { changed = true; break; }
            }
        }
        if (!changed) continue;
        output[b].swap(next);
        ready[b] = true;
        for (int to : {blocks[b].next,blocks[b].taken}) {
            if (to >= 0 && !queued[to]) { queue.push_back(to); queued[to] = true; }
        }
    }
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) if (ready[b]) transfer(b,true);
}

// 展开和指针递增后，同一个数组元素可能经过多条控制流边再次被读取。
bool SSA::reuseLoads(const std::set<int>& pure) {
    // 沿指针的定义传播所属对象。-1 表示还没有信息，-2 表示来源不确定或可能别名。
    std::vector<int> owner(nextTemp,-1), pred(blocks.size(),-1);
    std::vector<std::vector<int>> users(nextTemp);
    std::deque<int> queue;
    auto merge = [&](int id, int value) {
        if (value == -1 || owner[id] == value || owner[id] == -2) return;
        owner[id] = owner[id] == -1 ? value : -2;
        queue.push_back(id);
    };
    auto link = [&](Operand addr, int id) {
        if (temporary(addr)) users[addr.value].push_back(id);
        else merge(id,-2); // 数组形参可能与其他形参或全局数组重叠
    };
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        const auto& block = blocks[b];
        if (!block.reachable) continue;
        for (int to : {block.next,block.taken}) {
            if (to >= 0) pred[to] = pred[to] == -1 ? b : -2;
        }
        for (const auto& phi : block.phis) {
            if (phi.result.type != Type::IntAddr && phi.result.type != Type::CharAddr) continue;
            for (const auto& item : phi.inputs) link(item.second,phi.result.value);
        }
        for (const auto& q : block.code) {
            if (!temporary(q.result) || (q.result.type != Type::IntAddr && q.result.type != Type::CharAddr)) continue;
            if (q.op == Op::Addr) merge(q.result.value,q.arg1.value);
            else if (q.op == Op::IndexAddr || q.op == Op::Copy) link(q.arg1,q.result.value);
            else if (q.op == Op::Add) link(q.arg1.type == q.result.type ? q.arg1 : q.arg2,q.result.value);
            else merge(q.result.value,-2);
        }
    }
    while (!queue.empty()) {
        const int id = queue.front();
        queue.pop_front();
        for (int user : users[id]) merge(user,owner[id]);
    }

    // 单前驱路径可直接继承已知值。汇合点从空集开始，避免引用上一轮的地址版本。
    bool changed = false;
    std::vector<std::map<int,Operand>> known(blocks.size());
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        if (!blocks[b].reachable) continue;
        auto& code = blocks[b].code;
        auto& memory = known[b];
        if (pred[b] >= 0 && pred[b] < b) memory = known[pred[b]];
        std::map<int,std::size_t> stores;
        std::vector<bool> dead(code.size());
        for (std::size_t i = 0; i < code.size(); ++i) {
            auto& q = code[i];
            if (q.op == Op::ReadString || (q.op == Op::Call && !pure.count(q.arg1.value))) {
                memory.clear();
                stores.clear();
            }
            if (q.op == Op::PrintString) stores.clear();
            if (q.op != Op::Store && q.op != Op::Load) continue;
            const int id = temporary(q.arg1) ? q.arg1.value : -1;
            auto invalidate = [&](auto& entries) {
                for (auto it = entries.begin(); it != entries.end();) {
                    if (id < 0 || owner[id] < 0 || owner[it->first] < 0 || owner[id] == owner[it->first])
                        it = entries.erase(it);
                    else ++it;
                }
            };
            if (q.op == Op::Load) {
                if (id >= 0 && memory.count(id) && memory.at(id).type == q.result.type) {
                    q = {Op::Copy,memory.at(id),{},q.result};
                    changed = true;
                } else {
                    invalidate(stores); // 不能删去被此次读取观察到的写入
                    if (id >= 0) memory[id] = q.result;
                }
            } else {
                // 只删同一块内被同一地址完全覆盖的写入，不跨分支移动副作用。
                if (stores.count(id)) dead[stores.at(id)] = true;
                invalidate(memory);
                if (id < 0) continue;
                stores[id] = i;
                if (q.arg1.type != Type::CharAddr || q.arg2.type == Type::Char) memory[id] = q.arg2;
            }
        }
        std::size_t kept = 0;
        for (std::size_t i = 0; i < code.size(); ++i) if (!dead[i]) code[kept++] = code[i];
        changed |= kept != code.size();
        code.resize(kept);
    }
    return changed;
}

// 将不逃逸、只用合法常下标访问的小数组拆成普通局部标量，随后交给 SSA 提升。
void splitArrays(Function& f, int& symbol) {
    std::map<int,Object> arrays;
    for (const auto& obj : f.locals) {
        if (obj.arrayLength && *obj.arrayLength <= 64) arrays.emplace(obj.symbolId,obj);
    }
    if (arrays.empty()) return;
    std::map<int,int> bases, elements; // 数组首地址、元素地址对应的原数组符号编号
    for (const auto& q : f.instructions) {
        if (q.op == Op::Addr && arrays.count(q.arg1.value)) bases[q.result.value] = q.arg1.value;
        if (q.op == Op::IndexAddr && temporary(q.arg1) && bases.count(q.arg1.value))
            elements[q.result.value] = bases.at(q.arg1.value);
    }
    for (const auto& q : f.instructions) {
        auto check = [&](Operand a, bool first) { // first 表示该地址是否作为第一个操作数
            if (!temporary(a)) return;
            if (bases.count(a.value)) {
                int id = bases.at(a.value);
                if (arrays.count(id) && (!first || q.op != Op::IndexAddr || !immediate(q.arg2) ||
                    q.arg2.value < 0 || q.arg2.value >= *arrays.at(id).arrayLength)) arrays.erase(id);
            }
            // 元素地址只允许直接读写，传给其他指令则放弃拆分整个数组
            if (elements.count(a.value) && (!first || (q.op != Op::Store && q.op != Op::Load)))
                arrays.erase(elements.at(a.value));
        };
        check(q.arg1,true);
        check(q.arg2,false);
    }
    std::map<Location,int> ids; // 同一数组的同一下标共用一个局部符号
    for (auto& q : f.instructions) {
        if (q.op != Op::IndexAddr || !temporary(q.arg1) || !bases.count(q.arg1.value)) continue;
        int id = bases.at(q.arg1.value);
        if (!arrays.count(id)) continue;
        Location loc{id,q.arg2.value};
        if (!ids.count(loc)) {
            auto obj = arrays.at(id);
            obj.symbolId = symbol++;
            obj.arrayLength.reset();
            obj.name += "_" + std::to_string(loc.index);
            ids[loc] = obj.symbolId;
            f.locals.push_back(obj);
        }
        q = {Op::Addr, Operand::symbol(ids.at(loc),q.result.type), {}, q.result}; // 将下标寻址改为直接取局部标量的地址
    }
}

} // namespace ir
