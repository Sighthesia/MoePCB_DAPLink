# 里程碑记录

## 2026-12-15 — BLE 发现同步 / 板间互动 / Studio 控灯边界 / 灯效平滑

- **固件分支**：`feat/moepcb-studio-control-v2`，里程碑标签 `milestone-2026-12-15-ble-lighting-studio`（基于 `cirno` `d9f9fae`，29 个提交；灯效/同步代码止于 `3fab7f3`）
- **Studio 分支**：`feat/studio-ano-car`，里程碑提交 `389e802`（4 个提交，标签同名）
- **里程碑标签**：`milestone-2026-12-15-ble-lighting-studio`（两仓库均为本地附注标签，未推送）
- **状态**：已实板验收的固件镜像 `ad25dd6`；**工作分支尚未合并 `cirno`**

### 交付范围

1. **发现模式（nearby）**
   - 无连接的广播/扫描响应发现，按完整六字节身份区分对端；不建 BLE 连接、不授予工具权限。
   - 同帧同步：默认样式 30 s 匹配 **1535/1551 = 98.97%**（前一轮 98.86%），最长连续不匹配 1，帧差最大 1，同帧 RGB 2783/2783 相等。
   - 修复 WS2812 裸机 bit-bang 被中断破坏：仅在发送 bit 流期间屏蔽 PFIC 中断，不碰 `mstatus`。
   - 修复 nearby 空校正窗口把 `INT32_MIN` 钳成 `-1` 导致的 origin 漂移。
2. **板间互动叠加层**
   - 愤怒传播（扫描响应 flag + 固定伙伴 ANGRY 事件；显式释放立即清除，1 s 丢包兜底）。
   - 摸头 WINK 回应。
   - 协同充电：按住头部约 0.8 s 开始蓄力，两板同步 0→39 档，松开触发释放，离开恢复。
   - 所有互动保持为叠加层，不改写基础灯效状态。
3. **样式同步规则**
   - 发现模式：只有两板当前样式（图案+亮度）相同才自动同帧同步；本地切换只改本板并保持，对板不变；样式相同时自动恢复。
   - 固定伙伴模式：新增 STYLE 事件，本地样式变更加入对端同一共享帧（host 测试通过，未做双板实板验收）。
4. **灯效平滑（`ad25dd6`）**
   - 常态 ↔ 充电叠加层 160 ms 交叉淡入淡出，不再硬切。
   - 充电亮度 100 Hz 逐帧 1/256 单位平滑，稳定暖色渐变+慢波，不再逐帧随机换色闪烁。
   - 释放爆闪改为连续平滑波形并锁存释放段，无单帧 0↔255 闪烁。
   - 四档亮度改为统一约 32 帧线性渐变（icy 等 50 Hz 门控样式期间也按 100 Hz 推进）。
5. **Studio 控灯与身份边界**
   - 完整六字节 MoePCB 身份隔离，歧义身份拒绝合并；伙伴记录不等于授权。
   - USB/BLE 身份读取、locate-only、控灯经硬件内核路由；BLE 控灯要求实体键确认（未按返回 `0x65 0x00`）。
   - 加密配对、无线 UART、无线 CMSIS-DAP 仍未实现并保持不可用。

### 验证证据

- 灯效/按键/同步主机回归：73 项通过（`test_led_brightness`、`test_led_icy_star`、`test_led_transitions`、`test_panel_key`、`test_key_input`）；`make check`、`make test-nearby` 通过。
- Studio：`522 passed, 43 subtests passed`（`python3 -m pytest -o addopts='' -q`，2026-12-15）。
- 实板证据目录：
  - `docs/bench/2026-12-15-discovery-final/`：nearby 30 s 同步
  - `docs/bench/2026-12-15-interactions/`：互动遥测
  - `docs/bench/2026-12-15-style-rule/`：样式规则与自动恢复
  - `docs/bench/2026-12-15-led-transitions/`：灯效平滑主机结果与 3-2.2 活动叠加层序列（25→234→25，最大帧差 14，无单帧硬切）
- 镜像：`firmware/build/nearby/cirno_usb_dap_native_runtime_vcp.bin`
  - 固件版本字符串：`ad25dd6`
  - SHA-256：`571b3b1372421fcf7000b93b51595c3ba63396239a680206aeac8cec0f65912f`
  - 两板烧录均 `Verify OK`，0x04 回报 `ad25dd6`。

### 已知限制 / 未验收项

- 固定伙伴模式（`build_partner.py`）的 STYLE 传播与互动仅代码/host 测试，未做双板实板验收。
- Studio 真板控灯验收仍有未做项：BLE 0x30 按住实体键放行路径、USB 改图案/亮度的真板与本地恢复、反馈后像素一致性。
- 3-2.3 本地充电/亮度 RGB 序列因中途重枚举未采到；由主机逐帧测试覆盖。
- 动态样式（如 pattern 1/brightness 2）下 10 ms 采样匹配率降至 91.5–94.6%（帧差仍 ≤1），为已知帧边界相位抖动。
- OpenOCD/pyOCD 速率行为不一致与台面 flaky 仍未定位（不得声称根因）。
- `vcp-dma-refactor` 串口 DMA 分支仍未合并；本工作分支含 VCP 基线但未改变该分支决策。

### 后续决策

1. 是否将 `feat/moepcb-studio-control-v2` 合并入 `cirno`（当前未合并、未删除 worktree）。
2. 是否补做固定伙伴双板实板验收与 Studio 真板控灯验收。
3. 上述验收通过后再决定是否推送里程碑标签与清理工作分支。
