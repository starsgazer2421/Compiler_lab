#include "IR/Optimizer/SSA.h"

#include <algorithm>

namespace ir {

// 逆后序迭代求直接支配点，避免为每个块保存完整支配集合。
Dominance::Dominance(const std::vector<SSABlock>& blocks) : parent(blocks.size(),-1) {
    std::vector<int> order, rank(blocks.size(),-1);
    std::vector<std::vector<int>> pred(blocks.size());
    std::vector<std::pair<int,bool>> stack{{0,false}}; // 块号、是否已遍历完后继
    while (!stack.empty()) {
        auto [b,exit] = stack.back();
        stack.pop_back();
        if (exit) { order.push_back(b); continue; }
        if (rank[b] >= 0) continue;
        rank[b] = 0;
        stack.emplace_back(b,true); // 先压入退出标记，等所有后继处理完再记录本块
        for (int to : {blocks[b].taken,blocks[b].next}) {
            if (to < 0) continue;
            pred[to].push_back(b);
            stack.emplace_back(to,false);
        }
    }
    std::reverse(order.begin(),order.end());
    for (int i = 0; i < static_cast<int>(order.size()); ++i) rank[order[i]] = i; // 块号 → 逆后序编号
    parent[0] = 0;
    bool changed = true;
    while (changed) {
        changed = false;
        for (int b : order) {
            if (!b) continue;
            int common = -1;
            for (int p : pred[b]) {
                if (parent[p] < 0) continue; // 尚未求出直接支配点，留到下一轮处理
                if (common < 0) common = p;
                while (common != p) { // 沿支配树向上找各前驱最近的公共祖先
                    if (rank[common] > rank[p]) common = parent[common];
                    else p = parent[p];
                }
            }
            if (parent[b] != common) { parent[b] = common; changed = true; }
        }
    }
}

bool Dominance::dominates(int a, int b) const { // 从 b 沿父节点向上查找 a
    while (b > 0 && b != a) b = parent[b];
    return a == b;
}

// 在支配树上将只在一条分支中使用的纯表达式下沉，避免增加循环执行频次。
void SSA::sinkExpressions() {
    Dominance dom(blocks);
    std::vector<std::set<int>> uses(nextTemp); // 临时值编号 → 使用该值的基本块集合
    std::vector<int> depth(blocks.size());
    std::vector<std::vector<int>> pred(blocks.size());
    std::map<int,std::set<int>> loops; // 循环头 → 回边起点集合
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        if (!blocks[b].reachable) continue;
        for (int to : {blocks[b].next,blocks[b].taken}) {
            if (to < 0) continue;
            pred[to].push_back(b);
            if (dom.dominates(to,b)) loops[to].insert(b);
        }
        auto use = [&](Operand a, int block) { if (temporary(a)) uses[a.value].insert(block); };
        for (const auto& phi : blocks[b].phis)
            for (auto [from,a] : phi.inputs) use(a,from); // φ 的输入在对应前驱的出口使用
        for (const auto& q : blocks[b].code) { use(q.arg1,b); use(q.arg2,b); }
        use(blocks[b].condition,b);
    }

    // 分组展开后循环头可能排在循环体后面。沿前驱回溯自然循环，避免把不变量移回组内。
    for (const auto& [head,backs] : loops) {
        std::set<int> seen{head};
        std::vector<int> work(backs.begin(),backs.end());
        ++depth[head];
        while (!work.empty()) {
            const int b = work.back();
            work.pop_back();
            if (!seen.insert(b).second) continue;
            ++depth[b];
            work.insert(work.end(),pred[b].begin(),pred[b].end());
        }
    }

    std::vector<std::vector<Quad>> incoming(blocks.size()); // 各目标块要移入的四元式
    for (int b = 0; b < static_cast<int>(blocks.size()); ++b) {
        if (!blocks[b].reachable) continue;
        auto& code = blocks[b].code;
        std::vector<Quad> retained;
        for (const auto& q : code) {
            if (q.op <= Op::IndexAddr && q.op != Op::Div && q.op != Op::Mod &&
                uses[q.result.value].size() == 1) {
                const int dest = *uses[q.result.value].begin();
                if (dest > b && dom.dominates(b,dest) && depth[dest] <= depth[b]) { // 原块支配使用块，且移入后不增加估算的循环深度
                    incoming[dest].push_back(q);
                    continue;
                }
            }
            retained.push_back(q);
        }
        code.swap(retained);
    }
    for (std::size_t b = 0; b < blocks.size(); ++b) {
        auto& code = blocks[b].code;
        code.insert(code.begin(),incoming[b].begin(),incoming[b].end()); // 插到块首，保证先定义再使用
    }
}

} // namespace ir
