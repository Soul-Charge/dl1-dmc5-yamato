# 次元斩·绝碎屏双击
- 原版模组在碎屏时只结算一击。保留原终结倍率，碎屏起点追加同倍率纯斩，终结才击飞。
- 逐目标间隔 0.15 秒，末帧清算允许顺序补齐。避免全队列等待失效目标。
- 影响 tools/native/yamato_combat.cpp。首击死亡者跳过终结伤害。
- 验证 g++ -fsyntax-only -std=c++17 -fpermissive yamato_combat.cpp 退出 0。待实机检查补捕和护甲。
- 回滚可反向提交本检查点。
