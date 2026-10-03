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
    line_reset(dap)                                 # 线复位 51高/16低/51高（连续一条）
    # posted read：Transfer Count 是字面次数，0x02 = 两次传输。
    # **请求字节必须是 0x02 再 0x0E，不是 0x0E 0x0E。**
    # ADIv5 的 DP 读是投递式的：0x02 = DP 读 offset 0x00（DPIDR），这一拍只投递，
    # 读回来的是上一轮留在 RDBUFF 里的值；0x0E = DP 读 offset 0x0C（RDBUFF），
    # 这一拍才把 DPIDR 取回来。两次都读 0x0E 的话，DPIDR 从头到尾没被投递过。
    r = dap.cmd([0x05, 0x00, 0x02, 0x02, 0x0E])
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


def line_reset(dap, contiguous=True):
    """ADIv5 标准的线复位：51 个高 → 16 个低 → 51 个高。

    规范（ADIv5 §3.1.1 Line reset）要求：SWDIO 连续至少 50 个高时钟，之后至少
    16 个低时钟，然后才能发第一个请求。

    `contiguous=True`（默认）把三段塞进**同一条 DAP_SWJ_Sequence**，118 个时钟一次发完。

    为什么改这个：2026-10-02 抓到 XRDAP 参考探针在**同一套线**上的存档波形，
    它的复位与请求之间只有 112 us 空闲；我们拆成三条 USB 命令时中间有两次约 600 us
    的空闲（实测线上一共 1190 us）。目标的 DP 线复位状态机是否允许这么长的间断，
    规范没写，先按连续的试。

    `contiguous=False` 保留拆成三条的旧写法，用来和连续版对照 —— 这是唯一变量。
    """
    hi, lo = 51, 16
    if contiguous:
        bits = [1] * hi + [0] * lo + [1] * hi
        nbytes = (len(bits) + 7) // 8
        data = []
        for i in range(nbytes):
            byte = 0
            for b in range(8):
                k = i * 8 + b
                if k < len(bits) and bits[k]:
                    byte |= 1 << b
            data.append(byte)
        dap.cmd([0x12, len(bits)] + data)
        return
    dap.cmd([0x12, hi] + [0xFF] * 7)       # 51 个高
    dap.cmd([0x12, lo, 0x00, 0x00])        # 16 个低
    dap.cmd([0x12, hi] + [0xFF] * 7)       # 51 个高


def dp_transfer(dap, ops, clock_hz, turnaround=1, data_phase=False, resets=1,
                contiguous=True):
    """通用 DAP_Transfer：ops 是 (请求字节, 数据或 None) 的列表。

    **必须先发 DAP_Connect(SWD)。** 少了这一步，固件里 `DAP_Data.debug_port` 仍是
    DAP_PORT_AUTODETECT(0)，`DAP_Transfer` 的 switch 落到 `default:` 的
    `DAP_Dummy_Transfer`，回三个字节 `05 00 00` —— 那是固件常量，**不是线上的读数**。
    2026-09-30 排障时踩过：pyocd 在一种打开方式下不发 DAP_Connect，于是它报出来的
    FAULT / No ACK 全是空实现的返回值，"写有应答读没有"那个假不对称也是这么来的。
    判 ACK 之前先确认 DAP_Connect 发了。

    DAP_Transfer 的包格式（固件侧 DAP_ProcessCommand 会先把 request 指针推过命令
    ID，所以 DAP_SWD_Transfer 里那句 `request++; // Ignore DAP index` 跳掉的其实是
    **DAP Index** 字节，Transfer Count 落在包里的第 3 个字节）：

        [0] 0x05 命令   [1] DAP Index   [2] Transfer Count（字面次数）
        [3] 整条传输的 Request(APnDP/RnW)   [4..] 每项 1 字节请求 (+ 写则 4 字节数据)

    每项的请求字节位域（DAP.h:152-155）：bit0 APnDP(0=DP,1=AP)、bit1 RnW(0=写,1=读)、
    bit2 A2、bit3 A3。DP 寄存器偏移只有 4 位，所以 A[3:2] 就是偏移的高 2 位：

        偏移 0x00 DPIDR/ABORT  0x04 CTRL/STAT  0x08 SELECT  0x0C RDBUFF
        读       0x02          0x06            0x0A        0x0E
        写       0x00          0x04            0x08        0x0C

    返回 [(ACK, 数据或 None), ...]，一次传输一项。
    """
    dap.cmd([0x02, 0x01])                                    # DAP_Connect(SWD)
    if r_is_bad(dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))):
        return None
    set_turnaround(dap, turnaround, data_phase)
    for _ in range(resets):
        line_reset(dap, contiguous=contiguous)

    # DAP_Transfer 的报文只有 **3 个头字节**，后面紧跟每项的请求字节，
    # 中间没有占位的「Transfer Request」字节。
    #
    # 依据是 pyocd 的实际构造（probe/pydapaccess/dap_access_cmsis_dap.py:321-346，
    # 一个能和真探针配合工作的实现）：
    #     buf[pos] = Command.DAP_TRANSFER; pos += 1
    #     buf[pos] = self._dap_index;      pos += 1
    #     buf[pos] = transfer_count;       pos += 1
    #     for ...: buf[pos] = request; pos += 1; ...
    # 它算包长用的也是固定开销 3：send = self._size - 3 - 1*reads - 5*writes。
    #
    # **这里以前多塞了一个 0x00**，把后面所有请求字节整体右移一位。后果不是报错，
    # 是静默地读错寄存器：
    #   Transfer Count  = byte2 = len(ops)      （对）
    #   request[0]      = byte3 = 那个多余的 0x00 -> DP 写 offset 0x00（DP_ABORT）
    #   request[1]      = byte4 = 原本想发的第一个请求
    #   真正的最后一个请求字节根本不会被读。
    # 2026-10-02 在 SWD 线上抓到过证据：--dp-loop 发出的请求帧是 `10000001`，
    # 正是 request = 0x00 的编码（APnDP=0 RnW=0 A2=0 A3=0 parity=0 stop=0 park=1）。
    # 所以本项目此前所有 --dp-loop / --dp-scan / --turnaround-scan 的 ACK
    # 都是在读「一个 DP 写」的应答，与 DPIDR 无关。
    req = [0x05, 0x00, len(ops)]                        # 3 字节头，之后紧跟请求字节
    for rb, data in ops:
        req.append(rb)
        if data is not None:
            req += list(data.to_bytes(4, "little"))
    r = dap.cmd(req)
    dap.cmd([0x03])                                         # DAP_Disconnect
    if r is None or len(r) < 3 or r[0] != 0x05:
        return None
    out = []
    pos = 2
    for rb, data in ops:
        if pos >= len(r):
            break
        ack = r[pos] & 0x07
        if ack == ACK_OK and pos + 4 < len(r):
            out.append((ack, int.from_bytes(r[pos + 1:pos + 5], "little")))
            pos += 5
        elif ack == ACK_OK:
            out.append((ack, None))
            pos += 1
        else:
            out.append((ack, None))
            pos += 1
    return out


def r_is_bad(r):
    return r is None or len(r) < 2 or r[1] != 0x00


# 读 DPIDR 的正确两步投递式序列，见 dp_transfer() 的说明。
POSTED_DPIDR = [(0x02, None), (0x0E, None)]


def fill_start(dap):
    """让固件在主循环里自持续发 SWD 传送，不经 USB。

    动机：单次 DAP_Transfer 的 USB 往返实测 16.15 ms，一次传送在线上只有 436 us，
    **总线占用率 2.7%**。示波器 5 ms 的导出切片只能罩住约 19% 的周期，
    实测连续三次抓取全都只框到 9 个时钟（46 个被截断后的样子）。

    降占用率要改固件固定开销，但刷机期间没有流量可抓 —— 死锁。
    所以让固件自己发：主机发一条命令，主循环就一直跑到被关掉为止。
    """
    r = dap.cmd([0x80, DIAG_FILL_START])
    if r is None or len(r) < 3 or r[0] != 0x80 or r[1] != 1:
        raise RuntimeError("固件不支持自持续流量（应答 %s）—— 需要重刷固件"
                           % (r.hex(' ') if r else "超时"))


def fill_status(dap):
    """读回固件侧的自持续流量状态。

    应答布局（固件 DAP_vendor.c FILL_STATUS）：
        [0]=0x80  [1]=active  [2]=last ACK  [3..6]=count 小端 32 位
    """
    r = dap.cmd([0x80, DIAG_FILL_STATUS])
    if r is None or len(r) < 8:
        return None
    cnt = r[3] | (r[4] << 8) | (r[5] << 16) | (r[6] << 24)
    return {"active": r[1], "ack": r[2], "count": cnt}


def fill_stop(dap):
    dap.cmd([0x80, DIAG_FILL_STOP])


def burst_traffic(dap, ops, clock_hz, packets=200, per_packet=64, resets=0):
    """用 DAP_TransferBlock 连续发传送，把速率压到接近传送本身的长度。

    ## 为什么需要这个

    `--dp-loop` 实测**每轮 26.7 ms**（60 轮 1.60 秒），而一次传送只有 436 us
    （46 个时钟 x 9.47 us @105.6 kHz）。也就是说**总线只有 1.6% 的时间在动**。

    对示波器抓取的直接后果：导出切片 5 ms 宽，只能罩住约 19% 的轮次；
    实测三次抓取里只有一次框到内容，而且只框到 9 个时钟就被截断。

    26.7 ms 里的绝大部分是 **USB 往返** —— 每轮要走
    `DAP_Connect` / `DAP_SWJ_Clock` / `DAP_SWD_Configure` / `DAP_Transfer` /
    `DAP_Disconnect` 五条包。`DAP_TransferBlock`（0x06）把多次传送塞进
    **一个包**，往返次数降到 1/packets。

    这不是为了让波形变好看，是为了让「抓取窗口里必然有一个完整传送」
    从概率事件变成必然事件 —— 否则每抓一次都要重试，而重试的代价是
    可能抓到半个传送又被误当成「目标只有 9 个时钟」。
    """
    dap.cmd([0x02, 0x01])                                   # DAP_Connect(SWD)
    dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))  # DAP_SWJ_Clock
    dap.cmd([0x13, 0x00])                                   # DAP_SWD_Configure(周转=1)
    for _ in range(resets):
        line_reset(dap)
    n = 0
    # 每包发 32 次传送而不是全部塞进一个 huge 循环：
    # Ctrl-C 的 KeyboardInterrupt 只能在 Python 字节码边界抛出，
    # 若 1000 个包在一个循环里，中断时 n 一次都没累加回去，
    # 表现为「共发 0 次传送」—— 实际是发了很多，计数丢了。
    for _ in range(packets):
        # DAP_TransferBlock(0x06) 的包格式（DAP.c: DAP_SWD_TransferBlock）：
        #   [0]=命令  [1]=DAP Index  [2]=Transfer Count 高字节  [3]=Transfer Count 低字节
        #   [4..]=每项的请求字节（读则每项 1 字节，写则再加 4 字节数据）
        # **count 是两字节、从 request+2 开始**，且 *(request+3) 用来判读/写 ——
        # 写成 [0x06, index, count, req...] 会整体错位一位，固件直接拒收
        # （response[0] != 0x06，实测 burst_traffic 返回 0）。
        # 改用 DAP_Transfer(0x05)，包格式已在本工具里多次实测正确：
        #   [0]=命令 [1]=DAP Index [2]=Transfer Count（字面次数）[3..]=请求字节
        #
        # 为什么不用 DAP_TransferBlock(0x06)：按固件源码解读出的 count 能让
        # 它回出 ACK 字节，但 **response count 恒为 0** —— 一次传送都没执行
        # （DAP.c: DAP_SWD_TransferBlock 里 `request_count == 0` 直接 goto end）。
        # 实测包 [06 00 00 01 02 0E] -> 应答 `06 00 00 07`，count 字段是 0。
        # 三种 count 布局（单字节/两字节/带尾字节）全部得到 count 0，
        # 所以这条路径按当前固件不可用，不在这里继续猜包格式。
        #
        # 代价：每条 DAP_Transfer 仍然是一次 USB 往返，
        # 所以下面用「一条包发尽可能多传送」也拿不到 100% 占用率。
        req = [0x05, 0x00, len(ops)]
        for rb, data in ops:
            req.append(rb)
            if data is not None:
                req += list(data.to_bytes(4, "little"))
        r = dap.cmd(req)
        if r is None or len(r) < 3 or r[0] != 0x05:
            return n
        n += 1
    dap.cmd([0x03])                                          # DAP_Disconnect
    return n


DP_REGS = {
    0x00: "DPIDR / ABORT",
    0x04: "CTRL/STAT",
    0x08: "SELECT",
    0x0C: "RDBUFF",
}


def run_dp_scan(dap, clock_hz):
    """把 DP 上的四个寄存器挨个读一遍、挨个写一遍，逐次报 ACK。

    为什么要这么扫：AGENTS.md 记着一个至今没解释的不对称 —— **DP 写有应答
    (FAULT 0b100)，DP 读一律 0b111**。0b100 意味着目标**认出了帧**，0b111 意味着没
    认出，两者指向完全不同的原因。既然写能被认出，就该知道读到底卡在哪一步：
    是请求字节本身没被认，还是应答相位根本没读到。

    顺带把 DPIDR 的正确读法一起验掉。`--idcode` 一直在发 `0x0E 0x0E`，而 0x0E 是
    **读 RDBUFF**，不是读 DPIDR（DPIDR 是偏移 0x00，读它要 0x02）。连着读两次
    RDBUFF 拿不到 DPIDR。正确的投递式读法是：先投递读 DPIDR(0x02)，再读
    RDBUFF(0x0E) 取回结果。
    """
    print(f"\n== DP 寄存器扫描（{clock_hz // 1000} kHz）==")
    print("  ACK 0b001=OK  0b100=FAULT(目标认出了帧)  0b111=没应答(无分辨力)")

    print("\n-- 逐个读 --")
    for off, name in DP_REGS.items():
        rb = off | 0x02                                     # RnW=1
        res = dp_transfer(dap, [(rb, None)], clock_hz)
        if res is None:
            print(f"  读 0x{off:02X} {name:<12} 探针无响应")
        else:
            ack, val = res[0]
            tail = f"  值={val:08X}" if val is not None else ""
            print(f"  读 0x{off:02X} {name:<12} ACK=0b{ack:03b}{tail}")

    print("\n-- 逐个写（写 0，不改状态；SELECT 写 0 = 选 AP0）--")
    for off, name in DP_REGS.items():
        rb = off & 0xFC                                     # RnW=0
        res = dp_transfer(dap, [(rb, 0)], clock_hz)
        if res is None:
            print(f"  写 0x{off:02X} {name:<12} 探针无响应")
        else:
            print(f"  写 0x{off:02X} {name:<12} ACK=0b{res[0][0]:03b}")

    print("\n-- DPIDR 正确投递式读：先 0x02 投递，再 0x0E 取回 --")
    res = dp_transfer(dap, POSTED_DPIDR, clock_hz)
    if res is None:
        print("  探针无响应")
    else:
        for (rb, _), (ack, val) in zip(POSTED_DPIDR, res):
            tail = f"  值={val:08X}" if val is not None else ""
            print(f"  请求 0x{rb:02X}  ACK=0b{ack:03b}{tail}")

    print("\n-- 对照：旧写法 0x0E 0x0E（连读两次 RDBUFF，拿不到 DPIDR）--")
    res = dp_transfer(dap, [(0x0E, None), (0x0E, None)], clock_hz)
    if res is not None:
        for i, (ack, val) in enumerate(res):
            tail = f"  值={val:08X}" if val is not None else ""
            print(f"  第 {i + 1} 项 0x0E  ACK=0b{ack:03b}{tail}")


# --- SWDIO 引脚自证（厂商命令 0x80，2026-10-02 加）--------------------------
#
# 目标在我们的探针上一次都没有接管过总线，而请求帧、时钟、线复位都已核对正确。
# 唯一剩下的疑点是：周转期间 SWDIO 到底有没有真的变成高阻输入。
#
# 从外面量分不开：释放态和推挽态的电平**都是 3.3 V**。能分开的是**边沿**：
#   推挽            -> ns 级上升沿
#   40k 上拉 + 10M 探头 -> tau ≈ 0.8 us
# 三个数量级。而 `SWJ_Sequence` 只有 SET/CLR，固件里没有让引脚停在释放态的路径，
# 所以这条边沿只能由固件自己产生（--pin-edge），示波器抓它的形状。

DIAG_RELEASE = 0x00
DIAG_READ = 0x01
DIAG_RESTORE = 0x02
DIAG_DRIVE_HIGH = 0x03
DIAG_DRIVE_LOW = 0x04
DIAG_LOW_THEN_RELEASE = 0x05
DIAG_REF_RELEASE = 0x06
DIAG_REF_READ = 0x07
DIAG_REF_LOW_RELEASE = 0x08
DIAG_REF_DRIVE_LOW = 0x09
DIAG_REF_DRIVE_HIGH = 0x0A
DIAG_SET_SAMPLE = 0x0B
DIAG_GET_SAMPLE = 0x0C
DIAG_FILL_START = 0x0D
DIAG_FILL_STOP = 0x0E
DIAG_FILL_STATUS = 0x0F

CFG_MODE = {0: "模拟输入", 1: "浮空", 2: "推挽/开漏", 3: "复用推挽"}


def pin_diag_read(dap):
    """读回 GPIO 寄存器并解出 nibble 与实际电平。"""
    r = dap.cmd([0x80, DIAG_READ])
    # 应答 = 回显 0x80 + 14 字节负载
    if r is None or len(r) < 15 or r[0] != 0x80:
        print(f"  厂商诊断读回失败 -> {r.hex() if r else '超时'}（{len(r) if r else 0} 字节）")
        return None
    by = r[1:15]
    print("  原始应答        %s" % r.hex())
    who = "本诊断命令" if by[0] else "SWD_Transfer 的周转"
    dio_nib, clk_nib = by[1], by[2]
    dio_lv, clk_lv, outdr = by[3], by[4], by[5]
    dio_mode = CFG_MODE.get(dio_nib & 0x3, "?")
    clk_mode = CFG_MODE.get(clk_nib & 0x3, "?")
    dio_cnf = (dio_nib >> 2) & 0x3
    print("  SWDIO (PB15)  CFG nibble = 0x%X  -> MODE=%s CNF=%d (%s)"
          % (dio_nib, dio_mode, dio_cnf, {0: "MODE=00/CNF=00 无上下拉",
                                            1: "MODE=00/CNF=01 下拉",
                                            2: "MODE=00/CNF=10 上拉",
                                            3: "MODE=00/CNF=11 保留"}.get(dio_cnf, "?")))
    print("  SWCLK (PB13)  CFG nibble = 0x%X  -> MODE=%s" % (clk_nib, clk_mode))
    print("  实际电平        SWDIO=%s  SWCLK=%s   OUTDR(上拉方向)=%d"
          % ("高" if dio_lv else "低", "高" if clk_lv else "低", outdr))
    print("  释放来源        %s" % who)
    print("  CFGLR=0x%04X  CFGHR=0x%04X  INDR=0x%04X  OUTDR=0x%04X"
          % (by[6] | by[7] << 8, by[8] | by[9] << 8, by[10] | by[11] << 8, by[12] | by[13] << 8))
    mode_ok = (dio_nib == 0x8)
    print("  判定            SWDIO %s 释放态(nibble=0x8 = 输入+上拉)"
          % ("**确实处于**" if mode_ok else "**不处于**"))
    return mode_ok


def run_pin_diag(dap, action, hold_us=200, sample_offset=0):
    print("\n== SWDIO 引脚自证：%s ==" % action)
    if action == "release":
        dap.cmd([0x80, DIAG_RELEASE])
        print("  已释放并保持（跨 USB 包不恢复）。现在可以用示波器量电平或抓边沿。")
    elif action == "read":
        pin_diag_read(dap)
    elif action == "restore":
        dap.cmd([0x80, DIAG_RESTORE])
        print("  已收回推挽。")
    elif action == "drive-high":
        dap.cmd([0x80, DIAG_DRIVE_HIGH])
        print("  已推挽驱高。")
    elif action == "drive-low":
        dap.cmd([0x80, DIAG_DRIVE_LOW])
        print("  已推挽驱低。")
    elif action in ("fill-start", "fill-stop", "fill-status"):
        if action == "fill-start":
            fill_start(dap)
            print("  自持续流量已开启 —— 固件主循环会一直发 SWD 传送直到 fill-stop。")
        elif action == "fill-stop":
            fill_stop(dap)
            print("  自持续流量已停止。")
        else:
            st = fill_status(dap)
            if st is None:
                print("  读回失败（超时）")
            else:
                print("  active=%d  最近 ACK=0b%s  已发 %d 次传送"
                      % (st["active"], format(st["ack"], "03b"), st["count"]))
    elif action in ("sample", "sample-read"):
        # 设/读 SWDIO 采样偏移：SWCLK 下降沿之后、读 INDR 之前的短延时迭代次数。
        # 目标在下降沿后约 30 ns 才把数据放上 SWDIO（目标引脚本体实测 14/14 次），
        # 当前默认偏移 = 0，也就是下降沿后立刻采样，早了约 25~30 ns。
        # 每迭代约 3~4 个 CPU 周期 @96MHz ≈ 31~42 ns。
        if action == "sample-read":
            r = dap.cmd([0x80, DIAG_GET_SAMPLE])
            print("  当前采样偏移 = %s" % (r[1] | (r[2] << 8) if r and len(r) >= 3 else r))
            return
        v = sample_offset
        dap.cmd([0x80, DIAG_SET_SAMPLE, v & 0xFF, (v >> 8) & 0xFF,
                 (v >> 16) & 0xFF, (v >> 24) & 0xFF])
        print("  SWDIO 采样偏移已设为 %d 次迭代（约 %d ns）" % (v, v * 35))
    elif action in ("ref-release", "ref-read", "ref-low", "ref-edge", "ref-high"):
        # 参照脚 PA9 -> R6(100R) -> H1.2。和 SWDIO 走同一种路，用来测
        # 「CH32V20x 的内部上拉到底有多快」。同一块板、同一台仪器、同一个方法。
        which = action.split("-", 1)[1]
        if which == "release":
            dap.cmd([0x80, DIAG_REF_RELEASE])
            print("  参照脚 PA9(H1.2) 已释放（输入 + 内部上拉）并保持。")
        elif which == "read":
            r = dap.cmd([0x80, DIAG_REF_READ])
            if r is None or len(r) < 4 or r[0] != 0x80:
                print(f"  参照脚读回失败 -> {r.hex() if r else '超时'}")
            else:
                print("  PA9 CFG nibble = 0x%X  实际电平=%s  OUTDR=%d" % (
                    r[1], "高" if r[2] else "低", r[3]))
        elif which == "high":
            dap.cmd([0x80, DIAG_REF_DRIVE_HIGH])
            print("  参照脚 PA9 已推挽驱高。测 H1.2：3.3 V = 针对且 R6 贴；"
                  "0 V = 针错或 R6 没贴。")
        elif which == "low":
            dap.cmd([0x80, DIAG_REF_DRIVE_LOW])
            print("  参照脚 PA9 已推挽驱低。")
        else:
            print("  参照脚将驱低 %d us 后释放 —— 抓这条上升沿的形状，与 SWDIO 的对比：" % hold_us)
            dap.cmd([0x80, DIAG_REF_LOW_RELEASE, hold_us & 0xFF, (hold_us >> 8) & 0xFF])
            print("  已发出。")
    elif action == "edge":
        print("  固件将驱低 %d us 后释放 —— 抓这条**上升沿的形状**：" % hold_us)
        print("    推挽   -> ns 级（< 50 ns）")
        print("    40k 上拉 -> ~0.8 us")
        dap.cmd([0x80, DIAG_LOW_THEN_RELEASE, hold_us & 0xFF, (hold_us >> 8) & 0xFF])
        print("  已发出，示波器应当已经抓到那条沿。")
    return 0


def run_sample_scan(dap, offsets, clock_hz, rounds=20):
    """扫 SWDIO 采样偏移，每格统计 ACK 分布。

    这是一个分辨力实验。0b111 在多种状态（偏移太小/太大）下都是同一个数，
    单看一次没有意义；**如果某个偏移下出现 0b001 或 0b100，那才是有分辨力的观察**，
    因为那说明目标真的应答了 —— 而其他偏移下它不出现。

    每一格跑 rounds 轮取分布，是为了区分"稳定有效"和"蒙对一次"。
    """
    print("\n== SWDIO 采样偏移扫描（%d kHz，每格 %d 轮）==" % (clock_hz // 1000, rounds))
    print("  ACK 0b001=OK  0b100=FAULT(目标认出了帧)  0b111=没应答")
    best = []
    for off in offsets:
        dap.cmd([0x80, DIAG_SET_SAMPLE, off & 0xFF, (off >> 8) & 0xFF,
                 (off >> 16) & 0xFF, (off >> 24) & 0xFF])
        tally = {}
        for _ in range(rounds):
            res = dp_transfer(dap, POSTED_DPIDR, clock_hz, resets=0)
            if not res:
                tally["无响应"] = tally.get("无响应", 0) + 1
                continue
            ack = res[0][0]
            k = "0b" + format(ack, "03b")
            tally[k] = tally.get(k, 0) + 1
        line = "  偏移 %5d (~%5d ns): " % (off, off * 35) + "  ".join(
            "%s x%d" % (k, v) for k, v in sorted(tally.items()))
        hit = sum(v for k, v in tally.items() if k != "0b111")
        if hit:
            best.append((off, hit))
        print(line + ("   <<< 有应答" if hit else ""))
    if best:
        print("\n  => 有应答的偏移: " + ", ".join("%d(x%d)" % b for b in best))
    else:
        print("\n  => 全部偏移都是 0b111，采样时刻不是根因（或者需要更细的粒度/更低的时钟）")


def run_dp_loop(dap, rounds, clock_hz, contiguous=True, no_reset=False):
    """把**完全相同**的一条 DP 读重复 rounds 次，统计 ACK 和返回值的分布。

    为什么要统计分布而不是看一次：2026-09-30 这轮里，同一条读在不同轮次给出过
    0b111、0b100(FAULT)、0 三种互不相同的 ACK。**ACK 不稳定本身就是结论** ——
    说明读到的不是线上的确定性应答，而是噪声/错位被当成了应答。单看一次，
    任何一种都会被当成"有意义的结果"。

    所以这个统计是本项目最该先跑的一步：分布集中在一个值上才有判读价值，
    分布散开就说明后面所有基于 ACK 的结论都不成立。
    """
    print(f"\n== 同一条 DP 读重复 {rounds} 次（{clock_hz // 1000} kHz）==")
    acks = {}
    values = {}
    for _ in range(rounds):
        res = dp_transfer(dap, POSTED_DPIDR, clock_hz, contiguous=contiguous,
                          resets=0 if no_reset else 1)
        if res is None:
            acks["探针无响应"] = acks.get("探针无响应", 0) + 1
            continue
        for ack, val in res:
            key = f"0b{ack:03b}"
            acks[key] = acks.get(key, 0) + 1
            if val is not None:
                values[val] = values.get(val, 0) + 1
    dap.cmd([0x03])
    total = sum(acks.values()) or 1
    print("  ACK 分布：")
    for k, v in sorted(acks.items()):
        print(f"    {k:<12} ×{v:<5} ({100 * v / total:.1f}%)")
    if len(acks) > 1:
        print("  -> ACK 不唯一。这条读**没有确定性的应答**，任何单次读数都不可判读：")
        print("     把它当成\"目标不应答\"或者\"目标认出了帧\"都是在解读噪声。")
    if values:
        print("  取回的值分布：")
        for k, v in sorted(values.items()):
            print(f"    0x{k:08X}  ×{v}")
    else:
        print("  一次都没取回过值。")
    return 0 if len(acks) == 1 else 1


# DAP_SWJ_Pins 的位定义（DAP.h:144-149）。nRESET 是 bit7，SWCLK bit0，SWDIO bit1。
SWJ_PIN_NRESET = 1 << 7
SWJ_PIN_SWCLK = 1 << 0
SWJ_PIN_SWDIO = 1 << 1


def run_nreset_hold(dap, seconds, clock_hz):
    """把 nRESET 按住若干秒，用来在示波器上量这条线到底通不通。

    为什么需要单独一条命令：`DAP_ResetTarget` 的复位脉冲只有 25 ms，示波器很难
    稳定抓到，而且它返回 1 只说明固件写了 BSHR/BCR —— **引脚即使还是输入态，
    写寄存器也会成功**，所以那个返回值证明不了引脚被配成输出。

    按住不动就够了：示波器一眼能看出 H1.11 有没有跟着变。同时把引脚读回打出来，
    读回 1 = 线没通或者引脚没被驱动，后面所有读数都不成立。
    """
    print(f"\n== 按住 nRESET {seconds:g} 秒 ==")
    dap.cmd([0x02, 0x01])
    dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))

    # 选 nRESET、脚，目标电平 = 低
    r = dap.cmd([0x10, 0x00, SWJ_PIN_NRESET, 0x00, 0x00, 0x00, 0x00])
    print(f"  按下后引脚读回 = {r[1]:08b} (0x{r[1]:02X})" if r and len(r) > 1
          else "  按下无响应")
    if r and len(r) > 1 and not ((r[1] >> 7) & 1):
        print("  -> nRESET 读回 0：探针这脚确实被拉低了。")
        print("     但这只证明 PA3 是输出，**不证明线接到了目标** —— "
              "PA3->R14->H1.11->目标NRST 中间断一段，PA3 照样读到 0，"
              "而目标从头到尾没被复位过。")
        print("     要确认得看示波器：C4 现在探在哪？")
        print("       探在 H1.11  -> 应该看到 0 V 平台")
        print("       探在目标 NRST -> 应该看到 0 V 平台")
        print("     两处都还是 3.33 V 平线的话，就是中间断了。")
    else:
        print("  -> nRESET 读回 1：**这一位没被驱动**。要么 PA3->R14->H1.11 "
              "这条路不通，要么引脚没被配成输出。")
        print("     注意：DAP_ResetTarget 返回 1 并不能证明引脚是输出 —— "
              "写 BSHR/BCR 在输入态下也照样成功。")
    print(f"  现在保持按住 {seconds:g} 秒……")
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        time.sleep(0.05)

    # 释放
    dap.cmd([0x10, SWJ_PIN_NRESET, SWJ_PIN_NRESET, 0x00, 0x00, 0x00, 0x00])
    r = dap.cmd([0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00])
    print(f"  释放后引脚读回 = {r[1]:08b} (0x{r[1]:02X})" if r and len(r) > 1
          else "  释放无响应")
    dap.cmd([0x03])
    return 0


def run_connect_under_reset(dap, clock_hz, rounds=5):
    """connect-under-reset：按住目标复位不放，在复位态里读 DP IDCODE。

    这是「调试口不应答」的标准解法。目标跑进 Stop/Standby 之后调试域会掉线，
    正常的 connect 读不到 DP；但**目标被按在复位里时，DP 是活的** —— 所以要在
    复位还按着的时候完成线复位和 DPIDR 读，读完再释放。

    顺序不能换：必须先按住复位，再做线复位（那几十个时钟才作用在复位态的 DP 上），
    然后才是 DPIDR 读。中途一旦释放，目标跑起来就又掉了。

    固件侧要求 nRESET 真的接了线且 PIN_nRESET_OUT 不是空桩 —— 读回的引脚电平
    在这里当旁证打印出来：nRESET 读回 0 说明真的按住了；读回 1 说明这根线没通，
    后面所有读数都不成立。
    """
    print(f"\n== connect-under-reset（{clock_hz // 1000} kHz，每格 {rounds} 轮）==")
    dap.cmd([0x02, 0x01])                                     # DAP_Connect(SWD)
    dap.cmd([0x11] + list(clock_hz.to_bytes(4, "little")))    # DAP_SWJ_Clock
    set_turnaround(dap, 1, False)

    good = 0
    for i in range(rounds):
        # 1) 按住 nRESET（DAP_SWJ_Pins：value 位=目标电平，select 位=要驱动的脚）
        r = dap.cmd([0x10, 0x00, SWJ_PIN_NRESET, 0x00, 0x00, 0x00, 0x00])
        if r is None or len(r) < 2:
            print(f"  第 {i+1} 轮：DAP_SWJ_Pins 按下复位无响应")
            dap.cmd([0x03])
            return 1
        pins = r[1]
        # 2) 引脚读回里 nRESET 那一位必须是 0
        #
        # **注意这个检查的限度。** 它读的是 PA3 自己的 INDR，只能证明探针把这
        # 个脚驱成了低，**不能证明线接到了目标**：PA3 -> R14 -> H1.11 -> 目标 NRST
        # 中间任何一段断开，PA3 照样读到 0，而目标从头到尾没被复位过。
        # 2026-09-30 实测就是这个情况：读回 0x22（bit7=0）通过了，
        # 10 轮 connect-under-reset 全是 0b111，同时示波器在 NRST 那路上一直是
        # 3.33 V 平线。所以这里过了闸门**不等于**目标真的在复位里，
        # 下面的读数只在示波器同时看到复位脉冲时才算数。
        if (pins >> 7) & 1:
            print(f"  第 {i+1} 轮：nRESET 读回 = 1（探针这脚没被驱动）")
            print(f"    引脚读回 = 0x{pins:02X}。位7=1 说明 PA3 没被配成输出，"
                  f"后面的读数一律不作数。")
            dap.cmd([0x03])
            return 1

        # 3) 目标还在复位里，做线复位 + 读 DPIDR
        line_reset(dap)
        res = dp_transfer(dap, POSTED_DPIDR, clock_hz, resets=0)
        ack, idcode = res[0] if res else (None, None)

        # 4) 释放复位，让目标自己跑起来
        dap.cmd([0x10, SWJ_PIN_NRESET, SWJ_PIN_NRESET, 0x00, 0x00, 0x00, 0x00])

        if ack is None:
            print(f"  第 {i+1} 轮：探针对复位态无响应")
        elif ack == ACK_OK:
            good += 1
            print(f"  第 {i+1} 轮：ACK=0b{ack:03b}  **IDCODE=0x{idcode:08X}**")
        else:
            print(f"  第 {i+1} 轮：ACK=0b{ack:03b}  复位态下仍无有效应答")
    dap.cmd([0x03])
    print()
    if good:
        print(f"  结论：{good}/{rounds} 轮在复位态下读到了 DPIDR。")
        print("  目标平时不应答是因为调试域掉了（低功耗或固件改了调试状态），"
              "不是接线或探针的问题。")
        return 0
    print(f"  结论：按住复位也读不到（{good}/{rounds}）。")
    print("  那么问题不在低功耗。要么复位线没接到目标（看上面 nRESET 的读回），")
    print("  要么这根 SWD 线本来就没接到目标的 SWDIO。")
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
    line_reset(dap)                                 # 线复位 51高/16低/51高（连续一条）

    # DAP_Transfer 的 Transfer Count 在本实现里是**字面次数**，不是"次数-1"：
    # DAP.c 里是 while (request_count != 0) { request_count--; ... }，
    # 所以 0x00 = 零次传输（一次 SWD 都不发生），0x01 = 一次，0x02 = 两次。
    # 这点由反汇编确认：packet[2] 装进 s3，0x2f02 的 bnez s3 直接跳过整个循环，
    # 于是 response_value 停在 li a0,0 的初值上——报出来是 0x00，
    # 那不是线上读数，是固件常量。
    #
    # 读 DPIDR 必须做 posted read（ADIv5 的 DP 读是投递式的）：
    # **请求字节必须是 0x02 再 0x0E，不是 0x0E 0x0E** ——
    #   0x02 = APnDP0 | RnW1 | A2A3=00 = DP 读 offset 0x00（DPIDR）：只投递，
    #          这一拍读回来的是上一轮留在 RDBUFF 里的值；
    #   0x0E = APnDP0 | RnW1 | A2A3=11 = DP 读 offset 0x0C（RDBUFF）：取回 DPIDR。
    # 两次都读 0x0E 的话，DPIDR 那一拍从来没被投递过，取回的是陈旧值。
    # 位域见 DAP.h:152-155（APnDP/RnW/A2/A3）与 DAP.h:205-210（DP 寄存器偏移）。
    r = dap.cmd([0x05, 0x00, 0x02, 0x02, 0x0E])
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
            line_reset(dap, contiguous=contiguous)  # 线复位 51高/16低/51高
            # posted read：count 是字面次数，0x02 = 两次传输。
            # 请求字节两个都是 0x0E（读 DPIDR），第二次才拿到真正的值。
            # 详见 run_idcode() 里的说明。
            r = dap.cmd([0x05, 0x00, 0x02, 0x02, 0x0E])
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
    ap.add_argument("--dp-scan", action="store_true",
                    help="DP 四个寄存器逐个读写，逐次报 ACK（查\"写有应答读没有\"）")
    ap.add_argument("--no-reset", action="store_true",
                    help="不在线复位之后直接发传送。只为了把「传送」单独罩进示波器窗口；复位本身已单独核对过（51高/16低/51高，线上实测）")
    ap.add_argument("--pin-diag", choices=["release", "read", "restore",
                                                  "drive-high", "drive-low", "edge",
                                                  "ref-release", "ref-read", "ref-low",
                                                  "ref-edge", "ref-high",
                                                  "sample", "sample-read",
                                                  "fill-start", "fill-stop",
                                                  "fill-status"],
                    help="SWDIO 引脚自证（厂商命令 0x80）：释放/读回寄存器/推挽驱动，"
                         "以及 edge = 驱低后释放，让示波器抓那条上升沿的形状")
    ap.add_argument("--sample-offset", type=int, default=0,
                    help="SWDIO 采样偏移迭代次数（仅 --pin-diag sample 用）")
    ap.add_argument("--pin-edge-us", type=int, default=200, metavar="微秒",
                    help="--pin-diag edge 的低电平保持时间")
    ap.add_argument("--split-reset", action="store_true",
                    help="线复位拆成三条 DAP_SWJ_Sequence（中间有空闲），"
                         "默认是连续一条。这是与 XRDAP 参考波形唯一的结构差异")
    ap.add_argument("--dp-loop", type=int, metavar="轮数",
                    help="同一条 DP 读重复 N 次，统计 ACK 分布（ACK 不唯一时"
                         "后面所有单次判读都不成立）")
    ap.add_argument("--connect-under-reset", action="store_true",
                    help="按住目标复位不放，在复位态里读 DPIDR（调试域掉了的解法）")
    ap.add_argument("--reset-target", action="store_true",
                    help="只发一次 DAP_ResetTarget 复位脉冲")
    ap.add_argument("--nreset-hold", type=float, metavar="秒",
                    help="把 nRESET 按住若干秒，配合示波器量这条线通不通")
    ap.add_argument("--scan-rounds", type=int, default=3,
                    help="--turnaround-scan 每格读几轮，默认 3")
    ap.add_argument("--swdio-level", action="store_true",
                    help="读 SWDIO 在输入上拉下的电平，判断线上有没有东西拉低它")
    ap.add_argument("--idcode-loop", type=float, metavar="秒",
                    help="反复读 IDCODE，灌真实 SWD 流量（DIO 上有数据）")
    ap.add_argument("--fill", type=int, default=0, metavar="N",
                    help="用 DAP_TransferBlock 连续发 N 次 DP 读（一次 USB 包塞多次传送），"
                         "把总线占用率从 1.6%% 提到接近 100%%，供示波器抓取。"
                         "不加则用 --dp-loop，26.7 ms/轮，导出切片只能罩住 19%%")
    ap.add_argument("--burst", type=float, metavar="秒",
                    help="持续发 SWCLK 脉冲，供逻辑分析仪抓（Ctrl-C 提前停）")
    ap.add_argument("--burst-data", choices=["ones", "zeros"], default="ones",
                    help="--burst 期间 DIO 保持高，还是被固件硬驱低")
    ap.add_argument("--drive", metavar="CLK,DIO",
                    help="把 SWCLK/SWDIO 设成静态电平并保持，如 --drive 1,0")
    ap.add_argument("--hold", type=float, default=5.0, help="--drive 保持秒数")
    ap.add_argument("--clock", type=int, default=1000000, help="SWD 时钟 Hz")
    ap.add_argument("--dev", help="手动指定 hidraw 节点，如 /dev/hidraw5")
    ap.add_argument("--sample-scan", default="",
                    help="扫 SWDIO 采样偏移，逗号分隔，如 0,1,2,4,8,16,32,64,128。"
                         "每格 --sample-rounds 轮，统计 ACK 分布")
    ap.add_argument("--sample-rounds", type=int, default=20)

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
        if args.dp_scan:
            run_dp_scan(dap, args.clock)
            return
        if args.pin_diag:
            sys.exit(run_pin_diag(dap, args.pin_diag, args.pin_edge_us,
                                   args.sample_offset))
        if args.fill:
            n = 0
            # 一直填满，直到 Ctrl-C —— 抓取期间总线上必须一直有传送，
            # 否则 5 ms 的导出切片可能整个落在空闲里。
            print("持续发 SWD 传送（Ctrl-C 停）…每包 %d 次传送" % 64)
            try:
                while True:
                    n += burst_traffic(dap, POSTED_DPIDR, args.clock,
                                       packets=32)
            except KeyboardInterrupt:
                pass
            print("共发 %d 次传送" % n)
            return

        if args.sample_scan:
            dap.cmd([0x02, 0x01])                # DAP_Connect(SWD)
            dap.cmd([0x11] + list(args.clock.to_bytes(4, "little")))
            dap.cmd([0x03])                      # DAP_Disconnect
            offs = [int(x) for x in args.sample_scan.split(",") if x.strip()]
            run_sample_scan(dap, offs, args.clock, rounds=args.sample_rounds)
            return

        if args.dp_loop:
            sys.exit(run_dp_loop(dap, args.dp_loop, args.clock,
                                   contiguous=not args.split_reset,
                                   no_reset=args.no_reset))
        if args.nreset_hold:
            run_nreset_hold(dap, args.nreset_hold, args.clock)
            return
        if args.reset_target:
            r = dap.cmd([0x0A])
            print(f"\n== DAP_ResetTarget -> {r.hex() if r else '超时'}"
                  f"（1 = 固件真的驱动了 PA3/H1.11）")
            return
        if args.connect_under_reset:
            sys.exit(run_connect_under_reset(dap, args.clock, args.scan_rounds))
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
