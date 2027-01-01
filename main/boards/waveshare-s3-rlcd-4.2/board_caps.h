#ifndef RLCD_BOARD_CAPS_H
#define RLCD_BOARD_CAPS_H

// 板能力 caps（工单 63 多板脚手架）——**Kconfig 派生单一事实源**：
// BOARD_TYPE 三 choice（main/Kconfig.projbuild）→ 派生符号
// RLCD_BOARD_HAS_TOUCH / RLCD_BOARD_PANEL_ST7306 → 本头编译期常量 kCaps。
// UI/板级代码查询 caps **只此一个单点**；不存在第二份 caps 常量（首轮
// per-variant 手写 caps + static_assert 绑定方案已废弃——quoted include 的
// "包含文件所在目录优先"规则使 family 源文件永远命中 family 目录同名头，
// 变体头被遮蔽，B 板矩阵编译当场抓住；改单一来源后漂移在结构上不可能）。
// 变体差异中仅触摸引脚表留在各变体目录 variant_config.h（B/C 板专属，
// CONFIG_RLCD_BOARD_HAS_TOUCH 守门包含）。
// 本头依赖 sdkconfig.h = 设备构建专属（UI/sim/宿主测试不查询 caps——触摸
// 差异全部收敛在输入层，页面只见键事件，零 fork）。
#include "sdkconfig.h"

namespace rlcd_board {

struct BoardCaps {
    bool touch;         // CST836U 触摸（I2C 轮询式，无 INT/RST；B/C = true）
    bool panel_st7306;  // ST7306 面板（C = true；驱动 = 工单 64，本票 caps 先行）
};

inline constexpr BoardCaps kCaps = {
#if defined(CONFIG_RLCD_BOARD_HAS_TOUCH)
    /*.touch=*/true,
#else
    /*.touch=*/false,
#endif
#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    /*.panel_st7306=*/true,
#else
    /*.panel_st7306=*/false,
#endif
};

}  // namespace rlcd_board

#endif  // RLCD_BOARD_CAPS_H
