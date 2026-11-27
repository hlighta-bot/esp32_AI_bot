// ============================================================
// OP-4D.6C Part2 阶段A：分段计时插桩公共接口
//
// 仅用于测量 main loop 各环节耗时，不含任何业务逻辑，
// 不改变任何调用顺序与状态。
// 实现位于 main.cpp（op4d6c::acc / op4d6c::tick）。
// ============================================================

#pragma once

#include <Arduino.h>

namespace op4d6c {

enum Slot : int {
    SLOT_DISPLAY = 0,
    SLOT_WIFI,
    SLOT_MIC,
    SLOT_UPL,
    SLOT_EVT,
    SLOT_SER,
    SLOT_DELAY,
    SLOT_OTHER,
    SLOT_NET_RUN,
    SLOT_NET_WR,
    SLOT_NET_RD,
    SLOT_NET_CONN,
    SLOT_TOTAL,
    SLOT_COUNT
};

// 记录一次耗时样本（定义在 main.cpp）
void acc(int slot, uint32_t us);

inline uint32_t now()
{
    return (uint32_t)micros();
}

// 作用域计时：析构时上报，覆盖函数内所有 return 路径
class Scope {
public:
    explicit Scope(int slot) :
        _slot(slot),
        _t0(op4d6c::now()) {
    }

    ~Scope()
    {
        op4d6c::acc(_slot, op4d6c::now() - _t0);
    }

private:
    int _slot;
    uint32_t _t0;
};

} // namespace op4d6c
