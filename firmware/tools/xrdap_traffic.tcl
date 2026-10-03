# XRDAP 参考探针的持续 SWD 流量脚本（供示波器抓取用）
#
# 用途：给 SDS824X HD 一个稳定的、可重复的 SWD 突发，让抓取窗口罩住传送本身。
# 上一轮的存档（firmware/tools/samples/xrdap_transfer_100khz.txt）抓到的
# 32 位数据是 0x00030003，而 OpenOCD 读 0x5C001000 明明回 0x20036450 ——
# 说明那次抓的窗口落在了 init/握手阶段，不是那条 mrw。
# **抓取条件不可复现，存档就不能拿来对拍**，所以这里把命令写死。
#
# 用法：
#   openocd -s /usr/share/openocd/scripts -f interface/cmsis-dap.cfg \
#     -f target/stm32h7x.cfg -f firmware/tools/xrdap_traffic.tcl
#
# 注意 1：`adapter speed` 必须在 `init` 之前，OpenOCD 只在 init 时算时钟分频。
# 注意 2：`-f target/stm32h7x.cfg` 必须在 CLI 上，不能放进本文件。
#        放进配置文件时它在 init 之前生效，init 里就没有 target 了，
#        随后 `mrw` 会报 `invalid command name "mrw"`
#        （OpenOCD 0.12: gdb services need one or more targets defined）。
# 100 kHz 请求会被 XRDAP 实际给到 ~163 kHz（它对请求时钟有溢出），
# 所以波形里看到的频率不等于这里写的值 —— 那是它的行为，不是脚本的错。

adapter speed 100
transport select swd

init

# 反复读同一个 DP 寄存器，线上每轮都是两条连续的 DP 读：
#   0x02 = DP 读 offset 0x00 (DPIDR) 投递
#   0x0E = DP 读 offset 0x0C (RDBUFF) 取回
# 期望值 0x6BA02477。ACK 必须是 0b001。
set CHIP_ID 0x5C001000

# OpenOCD 在脚本模式下 `mrw` 不打印返回值，所以显式 echo ——
# 既是给人看的，也是抓完波形后确认「这轮读到的确实是这个值」的自证。
while {1} {
    set v [mrw $CHIP_ID]
    echo "CHIP_ID = $v"
    sleep 25
}

shutdown