#!/usr/bin/env python3
"""通过 USB HID 向 ReimuMoePCB DAPLink 发送 CMSIS-DAP 命令，验证命令通路。

用法：
    python3 firmware/tools/dap_probe.py            # 跑 DAP_Info 系列
    python3 firmware/tools/dap_probe.py --swd      # 额外做 SWD 线序测试

前置：先跑一次 `sudo firmware/tools/enable_dap_access.sh`，否则 hidraw 节点
权限是 root-only，会 PermissionError。

CMSIS-DAP over HID：64 字节 DAP 包走 EP1 OUT(0x01) / EP2 IN(0x82)。

注意 Linux hidraw 写语义（血泪教训）：write 缓冲区首字节被内核当作
Report ID。本设备报告描述符无编号报告，ID 恒为 0x00，所以每次必须写
65 字节 = [0x00, 64B DAP包]，内核剥掉首字节后把 64B 发往设备。
若直接写 64 字节且 DAP 命令号恰为 0x00（DAP_Info），首字节会被剥掉，
设备看到错位命令（曾误判为固件吞零，实为脚本帧错误；libusb 纯中断
传输已证明固件端协议完全正确）。读侧：设备发短包（实际响应长度），
hidraw 直接返回实际字节，无前缀。
"""
import argparse
import os
import select
import sys
import time

VID, PID = 0x1A86, 0x8019
REPORT = 64


def find_hidraw():
    """找到 1a86:8019 对应的 hidraw 节点。

    注意：/sys/class/hidraw/hidrawN/device/ 下不一定有 idVendor/idProduct 文件，
    可靠来源是 uevent 里的 HID_ID=bus:vendor:product。
    """
    base = "/sys/class/hidraw"
    if not os.path.isdir(base):
        return None
    for name in sorted(os.listdir(base)):
        try:
            uevent = open(os.path.join(base, name, "device", "uevent")).read()
        except OSError:
            continue
        for line in uevent.splitlines():
            if line.startswith("HID_ID="):
                _, vendor, product = line.split("=", 1)[1].split(":")
                if int(vendor, 16) == VID and int(product, 16) == PID:
                    return f"/dev/{name}"
    return None


class DapLink:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR)

    def close(self):
        os.close(self.fd)

    def cmd(self, req, timeout=1.5):
        """发一条 DAP 命令，返回响应字节（超时返回 None）。

        hidraw 写固定 65 字节：[ReportID=0x00, 64B DAP包]。
        """
        if len(req) > REPORT:
            raise ValueError(f"请求 {len(req)}B 超过 {REPORT}B")
        os.write(self.fd, b"\x00" + bytes(req) + b"\x00" * (REPORT - len(req)))
        ready, _, _ = select.select([self.fd], [], [], timeout)
        if not ready:
            return None
        return os.read(self.fd, REPORT)


# DAP_Info 查询项：(DAP_ID_*, 名称)，命令号 ID_DAP_Info = 0x00
INFO_ITEMS = [
    (0x01, "Vendor"),
    (0x02, "Product"),
    (0x03, "Serial"),
    (0x04, "FW Version"),
    (0xF0, "Capabilities"),
    (0xFE, "Packet Count"),
    (0xFF, "Packet Size"),
]


def run_info(dap):
    print("== DAP_Info (命令 0x00) ==")
    ok = 0
    for info_id, name in INFO_ITEMS:
        r = dap.cmd([0x00, info_id])
        if r is None:
            print(f"  {name:<14} 超时无响应")
            continue
        if len(r) < 2 or r[0] != 0x00:
            print(f"  {name:<14} 响应异常: {r.hex()}")
            continue
        n = r[1]
        payload = r[2:2 + n]
        if name == "Packet Count":
            print(f"  {name:<14} {payload[0] if payload else '?'}")
        elif name == "Packet Size":
            val = int.from_bytes(payload[:2], "little") if len(payload) >= 2 else "?"
            print(f"  {name:<14} {val}")
        elif name == "Capabilities":
            print(f"  {name:<14} 0x{payload.hex() if payload else '?'} "
                  f"(bit0=SWD, bit1=JTAG, bit4=Atomic)")
        else:
            print(f"  {name:<14} {payload.decode('latin1')!r} ({n} 字节)")
        ok += 1
    print(f"  -> {ok}/{len(INFO_ITEMS)} 项有响应")
    return ok


def run_swd(dap):
    """SWD 线序自检：只发线序不碰目标，验证 SWJ 层能跑。"""
    print("\n== SWD 线序自检 ==")

    # DAP_Connect(SWD)：期望回 02 01
    r = dap.cmd([0x02, 0x01])
    print(f"  DAP_Connect(SWD)           -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Clock: 设置 1MHz SWD 时钟，期望回 11 00
    r = dap.cmd([0x11] + list((1000000).to_bytes(4, "little")))
    print(f"  DAP_SWJ_Clock(1MHz)        -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Sequence: 发序列，期望回 12 00
    r = dap.cmd([0x12, 0x01, 0xFF])
    print(f"  DAP_SWJ_Sequence           -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Pins: 空闲读回引脚输入
    r = dap.cmd([0x10, 0x00, 0x00, 0x00])
    print(f"  DAP_SWJ_Pins(空闲)          -> {(r.hex() if r else '超时')}")

    # DAP_Disconnect：期望回 03 00
    r = dap.cmd([0x03])
    print(f"  DAP_Disconnect             -> {(r.hex() if r else '超时')}")


# DAP_Transfer 响应布局（见 cmsis_dap/DAP.c 的 DAP_SWD_Transfer 结尾）：
#   [0] 完成了几次传输  [1] 传输状态位  [2] ACK(3 bit)  [3..6] 读回的数据
DAP_TRANSFER_OK = 0x01
ACK_OK = 0b001
ACK_NO_TARGET = 0b111

# ARM 调试口 DPIDR 的 bit0 恒为 1，且读回全 0 / 全 1 都不可能是真器件。
KNOWN_CORES = {
    0x0BA01477: "Cortex-M0",
    0x2BA01477: "Cortex-M4",
    0x4BA01477: "Cortex-M7",
    0x2BA01477 | 0x00100000: "Cortex-M4 (r1p0)",
    0x0BA01477 | 0x00100000: "Cortex-M0 (r1p0)",
}


def set_turnaround(dap, turnaround, data_phase=False):
    """DAP_SWD_Configure：设 SWD 周转时钟数（1~4）和是否总是发数据相位。

    周转是探针放开 SWDIO 之后、开始采 ACK 之前空转的时钟数。固件里
    `DAP_Data.swd_conf.turnaround = (value & 0x03) + 1`，所以线上的取值是 1~4。

    为什么值得单独扫：周转期间 SWDIO 上是本机那根 40k 内部上拉在撑着，目标
    要靠它把总线接过去。只给一个时钟就采 ACK 的话，目标还没接管，采到的三位
    就全是 1 —— 正好是那个 0b111。有些目标能容忍，有些不能。
    """
    value = (turnaround - 1) & 0x03
    if data_phase:
        value |= 0x04
    r = dap.cmd([0x13, value])
    if r is None or len(r) < 2 or r[1] != 0x00:
        print(f"  DAP_SWD_Configure(周转={turnaround}"
              f"{', 数据相位' if data_phase else ''}) 失败 -> "
              f"{r.hex() if r else '超时'}")
        return False
    return True


def read_idcode_once(dap, clock_hz, turnaround, data_phase=False):
    """连一次 SWD、读一次 DP IDCODE，返回 (ACK, IDCODE)。

    单独抽出来是为了让 --turnaround-scan 能对每个参数组合做完全一样的动作，
    唯一的变量是周转时钟数 —— 这样读数之间的差异才能归到那一个参数上。
    """
    r = dap.cmd([0x02, 0x01])                      # DAP_Connect(SWD)
    if r is None or len(r) < 2 or r[1] != 0x01:
        return None, None
    dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))   # DAP_SWJ_Clock
    set_turnaround(dap, turnaround, data_phase)
    dap.cmd([0x12, 0x40] + [0xFF] * 8)            # 线复位 64 个全 1 时钟
    # posted read：Transfer Count 是字面次数，0x02 = 两次传输，两个请求字节都是
    # 读 DPIDR（0x0E），第二次才拿到真正的值。详见 run_idcode() 里的说明。
    r = dap.cmd([0x05, 0x00, 0x02, 0x0E, 0x0E])
    dap.cmd([0x03])                               # DAP_Disconnect
    if r is None or len(r) < 3 or r[0] != 0x05:
        return None, None
    count = r[1]
    acks = [r[2 + i * 4] & 7 for i in range(count + 1)] if len(r) > 2 else []
    ack = acks[-1] if acks else None
    off = 2 + (len(acks) - 1) * 4 + 1
    idcode = int.from_bytes(r[off:off + 4], "little") if ack == ACK_OK \
        and len(r) >= off + 4 else 0
    return ack, idcode


def run_turnaround_scan(dap, clock_hz, rounds=3):
    """扫周转时钟数 1..4（数据相位关/开），每个组合重连重读几轮。

    这是一个分辨力实验。0b111 是"那头没应答"的默认值，把它单独拿出来说明不了
    任何事；但如果**只有**某个周转值能读出 IDCODE，那就是有分辨力的结论：
    问题在探针放开 SWDIO 到采 ACK 之间给的等待不够，而不在目标、接线或协议格式。

    每一格读几轮再统计，是为了区分"真的稳定有效"和"碰巧蒙对一次"——
    一次成功在这个项目里已经栽过跟头（见 AGENTS.md 里的方法教训）。
    """
    print(f"\n== 周转时钟扫描（{clock_hz // 1000} kHz，每格 {rounds} 轮）==")
    print("  ACK 0b001 = 目标应答；0b111 = 没应答（默认值，没有分辨力）。")
    results = {}
    for data_phase in (False, True):
        for ta in (1, 2, 3, 4):
            tally = {}
            for _ in range(rounds):
                ack, idcode = read_idcode_once(dap, clock_hz, ta, data_phase)
                if ack is None:
                    tally["无响应"] = tally.get("无响应", 0) + 1
                else:
                    key = f"0b{ack:03b}"
                    tally[key] = tally.get(key, 0) + 1
                    if ack == ACK_OK and idcode:
                        results[(ta, data_phase)] = idcode
            dist = "、".join(f"{k}×{v}" for k, v in sorted(tally.items()))
            print(f"  周转={ta}  数据相位={'开' if data_phase else '关'}   {dist}")
    dap.cmd([0x03])
    print()
    if results:
        print("  读到了：")
        for (ta, dp), idcode in sorted(results.items()):
            print(f"    周转={ta} 数据相位={'开' if dp else '关'}"
                  f"  IDCODE=0x{idcode:08x}")
        best = sorted(results)[0]
        print(f"\n  结论：默认的周转=1 读不出，但周转={best[0]} 能读出 "
              f"IDCODE=0x{results[best]:08x}。")
        print("  这说明探针放开 SWDIO 到采 ACK 之间等待不够——目标和接线都是好的。")
        return 0
    print("  全部组合都没读出。0b111 区分不了\"目标不应答\"和\"线没接到目标\"，")
    print("  所以这一格没有结论。必须换一块已知能用的探针读同一套线，")
    print("  见 firmware/tools/CROSSCHECK.md。")
    return 1


def run_idcode(dap, clock_hz=1000000, turnaround=1, data_phase=False):
    """读目标 DP IDCODE —— 这一步才是"SWD 通路通不通"的判决。

    线序自检只证明 SWJ 层能发时钟和数据，那两根线就算接到空气里也一样会成功。
    只有目标在 DP 上应答，才是整条路真的通的证据。
    """
    print(f"\n== 目标 IDCODE（判决步，{clock_hz // 1000} kHz，"
          f"周转={turnaround}{'，数据相位' if data_phase else ''}）==")

    r = dap.cmd([0x02, 0x01])                      # DAP_Connect(SWD)
    if r is None or len(r) < 2 or r[1] != 0x01:
        print(f"  DAP_Connect 失败 -> {r.hex() if r else '超时'}，探针没连上 SWD")
        return None
    dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))   # DAP_SWJ_Clock
    set_turnaround(dap, turnaround, data_phase)
    dap.cmd([0x12, 0x40] + [0xFF] * 8)            # 线复位 64 个全 1 时钟

    # DAP_Transfer 的 Transfer Count 在本实现里是**字面次数**，不是"次数-1"：
    # DAP.c 里是 while (request_count != 0) { request_count--; ... }，
    # 所以 0x00 = 零次传输（一次 SWD 都不发生），0x01 = 一次，0x02 = 两次。
    # 这点由反汇编确认：packet[2] 装进 s3，0x2f02 的 bnez s3 直接跳过整个循环，
    # 于是 response_value 停在 li a0,0 的初值上——报出来是 0x00，
    # 那不是线上读数，是固件常量。
    #
    # 读 DPIDR 必须做 posted read（ADiv5 的 DP 读是投递式的）：
    # 第一次传输拿回上一轮留在 RDBUFF 里的值，第二次才拿到真正的 DPIDR。
    # 请求字节 = APnDP0 | RnW1 | A2A3=11 = 0x0E（DAP.h:152-155, 205-210）。
    #
    # 注意 0x0C 只能读不能写：RnW 位是 0，写它是往只读的 DPIDR 里写。
    r = dap.cmd([0x05, 0x00, 0x02, 0x0E, 0x0E])
    dap.cmd([0x03])                               # DAP_Disconnect
    if r is None:
        print("  DP IDCODE 读 -> 超时无响应")
        print("  结论：探针在 USB 上活着，但 SWD 传输没有回包。")
        return None
    # 应答 = <回显0x05><完成传输数><ACK0><数据0><ACK1><数据1>...
    # 注意没有报告号：hidraw 读回来就是 DAP 应答本身。
    # 真正的 IDCODE 在**最后一个** ACK 后面。
    if len(r) < 3 or r[0] != 0x05:
        print(f"  DP IDCODE 读 -> 响应异常: {r.hex()}")
        return None
    count = r[1]
    acks = [r[2 + i * 4] & 7 for i in range(count + 1)] if len(r) > 2 else []
    ack = acks[-1] if acks else -1
    print(f"  原始响应      -> {r[:15].hex()}   ACK=0b{ack:03b}"
          f" 完成传输数={count} 各次ACK={[f'0b{a:03b}' for a in acks]}")
    if ack != ACK_OK:
        if ack == ACK_NO_TARGET:
            print("  结论：SWDIO 上有上拉，但没有任何调试口应答。")
            print("        也就是说：探针在发，线是通的，只是那头没有目标。")
            print("        查目标供电、SWDIO 到目标那一段、目标是否进调试状态。")
        else:
            print(f"  结论：ACK 0b{ack:03b} 不是有效应答，有效的只有 0b001。")
            print("        0b100 (FAULT) 说明目标**认出了请求帧**但这次访问失败，")
            print("        和 0b111（根本没认出帧）是两回事，排查方向完全不同。")
        return None

    off = 2 + (len(acks) - 1) * 4 + 1
    idcode = int.from_bytes(r[off:off + 4], "little") if len(r) >= off + 4 else 0
    core = KNOWN_CORES.get(idcode)
    sane = idcode not in (0x00000000, 0xFFFFFFFF) and (idcode & 1) == 1
    print(f"  IDCODE        -> 0x{idcode:08x}"
          + (f"  ({core})" if core else ""))
    if not sane:
        print("  结论：ACK 有效但 IDCODE 不合法（bit0 必须为 1，且不能全 0 / 全 1），"
              "多半是线上的噪声被当成了应答。")
        return None
    print("  结论：目标在应答，探针到目标整条 SWD 链路都是通的。")
    return idcode


def run_burst(dap, seconds, clock_hz, chunk=255, data=0xFF):
    """持续发 SWCLK 时钟脉冲，DIO 保持指定电平。

    这是给"只能接 CLK/DIO、接不到灯带数据线"这种情况准备的：不需要上电自检，
    主机一发命令就有波形，所以逻辑分析仪可以先摆好再触发。判读极简——
    CH0 上有一条连续方波 = SWCLK 那一路（PB13 → R10 → H1.7）确实是通的；
    CH0 全平 = 那一段断的，或者探针没夹在 H1.7 上。

    data=0x00 时 DIO 被硬驱低一整轮，这是分辨"数据通路有没有问题"和
    "高阻线上阈值抖动"的关键：推挽驱动期间 CH1 必须是干净的整段低电平，
    如果照样抖，那就是仪器/线的问题而不是固件少驱了位。
    """
    period = 1.0 / clock_hz if clock_hz else 0.0
    print(f"\n== SWCLK 连续脉冲（{seconds:g} 秒，{clock_hz} Hz，DIO=0x{data:02X}）==")
    print("  现在可以触发逻辑分析仪，然后 Ctrl-C 停止。")
    dap.cmd([0x02, 0x01])                                   # DAP_Connect(SWD)
    r = dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))
    if r is None or len(r) < 2 or r[1] != 0x00:
        print(f"  DAP_SWJ_Clock 失败 -> {r.hex() if r else '超时'}")
        return
    print(f"  时钟已设为 {clock_hz} Hz，开始发。")

    deadline = time.monotonic() + seconds
    rounds = 0
    try:
        while time.monotonic() < deadline:
            # 0x12=ID_DAP_SWJ_Sequence, count=chunk, 数据全取 data
            dap.cmd([0x12, chunk] + [data] * ((chunk + 7) // 8))
            rounds += 1
            if period:
                time.sleep(min(chunk * period, 0.05))
    except KeyboardInterrupt:
        print("\n  已停止。")
    finally:
        dap.cmd([0x03])                                       # DAP_Disconnect
    total = rounds * chunk
    print(f"  共 {rounds} 轮 / 约 {total} 个时钟（{total * period * 1e3:.0f} ms）")


def run_drive(dap, swclk, swdio, seconds, clock_hz):
    """把 SWCLK / SWDIO 设成静态电平并保持一段时间。

    这是判"引脚到焊盘通不通"最干净的一招。CMSIS-DAP 的 DAP_SWJ_Pins 让固件
    自己去写 GPIO，所以它走的是和真实 DAP 会话完全一样的代码路径；而静态电平
    不需要抓时序，逻辑分析仪只要看电平变没变。

    配合抓两段就能定论：固件让 SWCLK=1 之后 CH0 变高 = 那一路通；
    电平纹丝不动 = 断的，或者探针不在那根线上。
    """
    value = (1 if swclk else 0) | (2 if swdio else 0)
    print(f"\n== 静态驱动 SWCLK={swclk} SWDIO={swdio}（保持 {seconds:g} 秒）==")
    dap.cmd([0x02, 0x01])                                   # DAP_Connect(SWD)
    r = dap.cmd([0x10, value, 0x03, 0x00, 0x00, 0x00, 0x00])
    if r is None:
        print("  DAP_SWJ_Pins 超时。")
        return
    print(f"  DAP_SWJ_Pins -> {r.hex()[:8]}")
    print("  现在可以抓逻辑分析仪。")
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        time.sleep(0.05)
    # 交还给 CMSIS-DAP 的正常状态：SWCLK 低、SWDIO 高
    dap.cmd([0x10, 0x02, 0x03, 0x00, 0x00, 0x00, 0x00])
    dap.cmd([0x03])                                          # DAP_Disconnect
    print(f"  已保持 {seconds:g} 秒并交还。")


def run_transfer_loop(dap, seconds, clock_hz):
    """反复做"线复位 + 读 DP IDCODE"，把真实 SWD 流量灌到线上。

    和 --burst 的区别：--burst 只发时钟、DIO 全高，看不出数据对不对；
    这里每一轮都是真正的 CMSIS-DAP 事务，DIO 上会出现请求位、周转和应答位，
    所以它能证明 SWDIO 那一路真的在传数据，而不只是通电。
    """
    print(f"\n== 持续 SWD 事务（{seconds:g} 秒，{clock_hz} Hz）==")
    dap.cmd([0x02, 0x01])
    r = dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))
    if r is None or len(r) < 2 or r[1] != 0x00:
        print(f"  DAP_SWJ_Clock 失败 -> {r.hex() if r else '超时'}")
        return
    dap.cmd([0x13, 0x00])
    print("  时钟已设好，开始灌事务。")
    deadline = time.monotonic() + seconds
    rounds = 0
    acks = {}
    try:
        while time.monotonic() < deadline:
            dap.cmd([0x12, 0x40] + [0xFF] * 8)        # 线复位 64 个全 1
            # posted read：count 是字面次数，0x02 = 两次传输。
            # 请求字节两个都是 0x0E（读 DPIDR），第二次才拿到真正的值。
            # 详见 run_idcode() 里的说明。
            r = dap.cmd([0x05, 0x00, 0x02, 0x0E, 0x0E])
            if r is not None and len(r) > 2:
                cnt = r[1]
                for i in range(min(cnt + 1, 2)):
                    if len(r) > 2 + i * 4:
                        a = r[2 + i * 4] & 0x07
                        acks[a] = acks.get(a, 0) + 1
            rounds += 1
    except KeyboardInterrupt:
        print("\n  已停止。")
    finally:
        dap.cmd([0x03])
    summary = "、".join(f"0b{a:03b}×{c}" for a, c in sorted(acks.items())) or "无应答"
    print(f"  共 {rounds} 轮事务，应答分布：{summary}")


def run_swdio_level(dap, clocks=64):
    """读 SWDIO 在"输入+本机内部上拉"下的电平，判断线上有没有东西在拉低它。

    这是判"H1 到目标那段线到底通没通"唯一靠得住的办法。理由：
    - 静态电平和空闲电平都没用。CH1 浮空时读数是 0，和被驱低一样；而一个
      接上但空闲的目标，它的 SWDIO 是无上下拉的输入，对节点电压几乎没有贡献，
      所以"接上"和"没接"测出来完全相同（实测 0.9978 / 115 次每毫秒，两种接法一样）。
    - 但 DAP_SWD_Sequence 带 DIN 时，固件会把 DIO 切成输入并打开内部上拉再采样。
      此时本机 40k 上拉在场：线上什么都没接就只有分析器自己的偏置在拉，读回全 1；
      如果目标（或任何东西）把线拉低，就会读回 0。

    所以 0xFF = 线上没有东西在拉低它；0x00 = 有东西在拉低它（目标真的接上了并驱动，
    或者这根线短到地）；中间值 = 分压悬空。
    """
    print(f"\n== SWDIO 输入上拉下的电平（{clocks} 个时钟采样）==")
    dap.cmd([0x02, 0x01])
    r = dap.cmd([0x11] + list((100000).to_bytes(4, "little")))
    if r is None or len(r) < 2 or r[1] != 0x00:
        print(f"  DAP_SWJ_Clock 失败 -> {r.hex() if r else '超时'}")
        return None
    dap.cmd([0x13, 0x00])
    # 0x1D=ID_DAP_SWD_Sequence, 1 个序列, info = 0x80(DIN) | clocks
    info = 0x80 | (clocks & 0x3F)
    r = dap.cmd([0x1D, 0x01, info])
    dap.cmd([0x03])
    if r is None or len(r) < 2:
        print("  采样超时")
        return None
    data = r[2:2 + ((clocks + 7) // 8)]
    if not data:
        print("  响应里没有采样数据")
        return None
    value = data[0]
    if value == 0xFF:
        verdict = "线上没有东西拉低它：这一段没接到目标，或目标完全没电"
    elif value == 0x00:
        verdict = "有东西把这根线拉低了：目标真的接上并驱动，或者这根线短到地"
    else:
        verdict = "悬空分压：既没被拉高也没被拉低，检查接线和共地"
    print(f"  采样值 0x{value:02x}   {verdict}")
    return value


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--swd", action="store_true", help="额外做 SWD 线序自检")
    ap.add_argument("--idcode", action="store_true",
                    help="读目标 DP IDCODE（判决步：线序自检接空气也会过）")
    ap.add_argument("--turnaround", type=int, choices=(1, 2, 3, 4), default=1,
                    help="SWD 周转时钟数，默认 1（固件默认值）")
    ap.add_argument("--data-phase", action="store_true",
                    help="写传输也总是发数据相位")
    ap.add_argument("--turnaround-scan", action="store_true",
                    help="周转 1..4 全扫一遍：分辨\"等待不够\"还是\"目标不应答\"")
    ap.add_argument("--scan-rounds", type=int, default=3,
                    help="--turnaround-scan 每格读几轮，默认 3")
    ap.add_argument("--swdio-level", action="store_true",
                    help="读 SWDIO 在输入上拉下的电平，判断线上有没有东西拉低它")
    ap.add_argument("--idcode-loop", type=float, metavar="秒",
                    help="反复读 IDCODE，灌真实 SWD 流量（DIO 上有数据）")
    ap.add_argument("--burst", type=float, metavar="秒",
                    help="持续发 SWCLK 脉冲，供逻辑分析仪抓（Ctrl-C 提前停）")
    ap.add_argument("--burst-data", choices=["ones", "zeros"], default="ones",
                    help="--burst 期间 DIO 保持高，还是被固件硬驱低")
    ap.add_argument("--drive", metavar="CLK,DIO",
                    help="把 SWCLK/SWDIO 设成静态电平并保持，如 --drive 1,0")
    ap.add_argument("--hold", type=float, default=5.0, help="--drive 保持秒数")
    ap.add_argument("--clock", type=int, default=1000000, help="SWD 时钟 Hz")
    ap.add_argument("--dev", help="手动指定 hidraw 节点，如 /dev/hidraw5")
    args = ap.parse_args()

    path = args.dev or find_hidraw()
    if not path:
        sys.exit("未找到 1a86:8019 的 hidraw 节点。板子没插？或先跑 "
                 "`sudo firmware/tools/enable_dap_access.sh`")

    print(f"hidraw 节点: {path}\n")
    dap = DapLink(path)
    try:
        if args.swdio_level:
            run_swdio_level(dap)
            return
        if args.turnaround_scan:
            sys.exit(run_turnaround_scan(dap, args.clock, args.scan_rounds))
        if args.idcode_loop:
            run_transfer_loop(dap, args.idcode_loop, args.clock)
            return
        if args.burst:
            run_burst(dap, args.burst, args.clock,
                      data=0x00 if args.burst_data == "zeros" else 0xFF)
            return
        if args.drive:
            bits = [b.strip() for b in args.drive.split(",")]
            if len(bits) != 2 or any(b not in ("0", "1") for b in bits):
                sys.exit("--drive 格式是 --drive CLK,DIO，每位是 0 或 1")
            run_drive(dap, bits[0] == "1", bits[1] == "1", args.hold, args.clock)
            return
        ok = run_info(dap)
        if args.swd:
            run_swd(dap)
        if args.idcode:
            sys.exit(0 if run_idcode(dap, args.clock, args.turnaround,
                                     args.data_phase) is not None else 1)
        sys.exit(0 if ok else 1)
    finally:
        dap.close()


if __name__ == "__main__":
    main()
