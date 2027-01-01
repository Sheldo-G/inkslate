# 工单 63 vendor 注记（本文件为本仓改动，上游原文见 VENDORING.md 存档）：
# 仅触摸板型编译源文件——A 板（CONFIG_RLCD_BOARD_HAS_TOUCH 未定义）注册
# 零源码组件，触摸驱动代码不进构建（"无触摸板型 caps 关闭 = 零开销"断言口径
# 的编译层保证）。INCLUDE_DIRS/REQUIRES 两分支恒同：IDF 早期展开阶段收集
# 依赖图时 Kconfig 不可见（main/CMakeLists 同款教训），静态边保证 A/B 图一致
# （esp_lcd 本就经 main 无条件入图，A 板零增量）。
if(CONFIG_RLCD_BOARD_HAS_TOUCH)
    idf_component_register(SRCS "esp_lcd_touch_cst836u.c" INCLUDE_DIRS "include" REQUIRES "esp_lcd")
else()
    idf_component_register(INCLUDE_DIRS "include" REQUIRES "esp_lcd")
endif()
