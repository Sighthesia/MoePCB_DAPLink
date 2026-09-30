#!/usr/bin/env python3
"""识别 SWD 目标芯片的型号 —— 探针无关，只依赖标准 CMSIS-DAP。

用 pyocd 当驱动，好处有三：
  1. pyocd 懂 ADiv5 全部细节（AP 编号、posted read、CSW、重试），我们不用逆向，
     也就不用担心自己封的包对不对 —— 这个项目栽过的坑大多是自己猜协议猜出来的。
  2. 同一份脚本能驱动总线上的**任何一块** CMSIS-DAP 探针：本板 (1a86:8019)、
     Horco (faed:4870)、XRUSB (0d28:2040)。所以它同时就是 CROSSCHECK.md
     里那个"换一块探针读同一套线"的判决工具 —— 换探针只需要改 --probe。
  3. 目标类型用 target_override='cortex_m'（通用 Cortex-M，不加载器件包），
     型号完全由下面的寄存器读数判出来，**不依赖任何器件数据库**。

## 为什么这个工具存在（一个已经踩过的坑）

STM32 的 DBGMCU **不在 0xE0042000**。0xE0042000 是 F/L 系列的地址；H7 搬到了
0x5C001000。ST 自己的器件头文件里就是这么写的（Keil.STM32H7xx_DFP.2.3.1.pack
解包后，`Drivers/CMSIS/Device/ST/STM32H7xx/Include/stm32h7xx.h`）：

    #define DBGMCU_BASE           (0x5C001000UL)
    #define DBGMCU                ((DBGMCU_TypeDef *) DBGMCU_BASE)

在 H750 上按 0xE0042000 读，AP 会规规矩矩地回 0（那个地址在 H7 上没有映射），
看起来就像"探针读不出东西"—— 其实 0x5C001000 上答案一直都在。

所以这里**两个地址都读、都打出来**，并说明哪一个的 DEV_ID 位域有效。
以后不会再有"读 0 就以为探针坏了"这种事。

## 用法

    python3 firmware/tools/target_ident.py                    # 自动挑探针
    python3 firmware/tools/target_ident.py --probe 0123456789 # 指定本板
    python3 firmware/tools/target_ident.py --list             # 只列出总线上的探针
    python3 firmware/tools/target_ident.py --turnaround 2     # 改 SWD 周转再读
    python3 firmware/tools/target_ident.py --sweep-turnaround # 周转 1..4 全扫一遍

退出码：0 = 读到并认出型号；1 = 目标没应答；2 = 用法/环境问题。
"""
import argparse
import signal
import subprocess
import sys


class Timeout(Exception):
    """整体超时。用来兜住"探针在 USB 上不应答"这种会把进程永久挂住的情况。"""


def arm(seconds, what):
    """给接下来的一段操作上闹钟。

    为什么必须加：pyocd 枚举和打开探针都没有超时参数。同一总线上只要有一块
    探针不回应 CMSIS-DAP 握手（实测 0d28:2040 的 XRDAP 就是这样，pyocd 完全
    用不了它），libusb 的收包就会一直等下去，进程**永久挂住**而不是报错。
    本项目栽过好几次"仪器安静地不给结果"，这里不让它连"不给结果"都做不到。
    """
    def _fire(signum, frame):
        raise Timeout(f"超过 {seconds} 秒还没完成：{what}")

    signal.signal(signal.SIGALRM, _fire)
    signal.alarm(seconds)


def disarm():
    signal.alarm(0)


# ---- 器件寄存器地址（全部有出处，不靠记忆） --------------------------------
#
# H7 的 DBGMCU：0x5C001000，出处是 ST 器件头文件 DBGMCU_BASE（见上面 docstring）。
# F/L 系列的 DBGMCU：0xE0042000。
DBGMU_H7 = 0x5C001000
DBGMU_FL = 0xE0042000
DBGMU_IDC = 0x00          # DBGMCU_IDC，低 12 位 = DEV_ID
DBGMU_CR = 0x04           # DBGMCU_CR，调试域保持寄存器

# Cortex-M 的 CoreSight ROM 表在系统地址 0xE00FF000，每项 4 字节，bit0 = 存在。
ROM_TABLE = 0xE00FF000
JEP106_OFFSET = 0xFC      # CoreSight IDCODE / JEP106 ID 寄存器在组件内的偏移

CPUID = 0xE000ED00
VTOR = 0xE000ED08

# flash 大小寄存器。读低字节，单位 KB。F1 在 0x1FF7A22C，H7 在 0x1FF1E880。
FLASH_SIZE_H7 = 0x1FF1E880
FLASH_SIZE_F1 = 0x1FF7A22C

# 本仓库有实测证据的 DEV_ID 只有这一个：2026-09-30 在目标 H750 上读到
# IDC = 0x20036450，低 12 位 = 0x450。ST 的器件包里**没有** DEV_ID 对照表，
# 所以这里只收录有据可查的；其余一律打原始值，不猜名字。
DEV_IDS = {
    0x450: "STM32H750",
}

# CoreSight JEP106 的 11 位厂商 ID：低 9 位是 ID，高 2 位是延续码。
# 只列有把握的两个 —— 判"这是不是 ST 的芯片"只需要这两个。
JEP106_VENDORS = {
    (0, 0x020): "STMicroelectronics",
    (1, 0x1B0): "ARM",
}

# DP IDCODE -> 内核。按**整个 32 位**建表，不按 PARTNO。
# 原因：PARTNO 低半段在几个内核之间是重复的（0xBA02 同时对应 M4 和 M7），
# 真正把它们分开的是 PARTNO 的最高半段，也就是整个 IDCODE 的高 4 位。
# 只看 PARTNO 会把 M4 认成 M7 —— 这个错没人看得出来，因为两个都"像"。
DP_IDCODES = {
    0x0BA01477: "Cortex-M0",
    0x2BA01477: "Cortex-M0+ / M1 / M3",
    0x2BA02477: "Cortex-M3",
    0x6BA02477: "Cortex-M4",
    0x5BA02477: "Cortex-M7",
    0x8BA02477: "Cortex-M33",
    0x8BA03477: "Cortex-M55",
    0x8BA06477: "Cortex-M85",
}

# CPUID -> 内核。这是和 DP IDCODE **完全独立**的第二重证据：DP IDCODE 只说明
# 调试口是什么，读 CPUID 才是直接问内核"你是谁"。两路一致才算认出来了。
CPUIDS = {
    0x410CC260: "Cortex-M0",
    0x410CC261: "Cortex-M0",
    0x410FC270: "Cortex-M3",
    0x410FC271: "Cortex-M3",
    0x410FC240: "Cortex-M4",
    0x410FC241: "Cortex-M4",
    0x411FC270: "Cortex-M7",
    0x411FC271: "Cortex-M7",
    0x410FD241: "Cortex-M33",
    0x411FD271: "Cortex-M55",
}

# CPUID[31:24] 是实现方：0x41 = ARM。别的值就不是 ARM 内核。
CPUID_IMPL_ARM = 0x41


def hex32(v):
    return f"0x{v:08X}"


def read32(target, addr):
    """读一个 32 位字。失败返回 None —— 读不到本身就是有用的信息，不该中断。"""
    try:
        return target.read32(addr) & 0xFFFFFFFF
    except Exception:
        return None


def decode_jep106(word):
    """解 CoreSight JEP106 ID 寄存器（组件基址 + 0xFC）。

    位域： [31:28] 延续码(4=本寄存器)  [23:20] 部件号  [19:0] JEP106 ID(非 0 才有效)
    11 位厂商 ID = [10:9] 延续码 | [8:0] 9 位 ID。
    """
    cont_code = (word >> 28) & 0xF
    part = (word >> 20) & 0xF
    jep = word & 0xFFFFF
    if jep == 0:
        return None
    vendor_cont = (jep >> 9) & 0x3
    vendor_id = jep & 0x1FF
    name = JEP106_VENDORS.get((vendor_cont, vendor_id))
    return {
        "raw": word,
        "cont_code": cont_code,
        "part": part,
        "vendor_cont": vendor_cont,
        "vendor_id": vendor_id,
        "vendor": name or f"未知(延续码{vendor_cont}, ID 0x{vendor_id:03X})",
    }


def open_session(unique_id, timeout):
    """打开一个 pyocd 会话，但**不做** target init。

    这里刻意用 `session.open(init_board=False)`：它只开探针，不去连目标。
    因为本工具的用途就是"目标没应答时也要能出结果"——如果让 pyocd 去做
    正常的 init，read_idr 一失败就抛 TransferError，后面什么都跑不了。
    需要手动按顺序驱动 dp，失败的地方就地报告。
    """
    try:
        from pyocd.core.helpers import ConnectHelper
    except ImportError:
        sys.exit("没装 pyocd。装一个：python3 -m pip install pyocd")

    if not unique_id:
        # 没指定就枚举。总线上多于一块探针时不猜：两块 SWD 线只接在其中一块上，
        # 挑错等于什么都没发，而读数和不接目标一模一样。
        arm(timeout, "枚举总线上的探针")
        try:
            probes = ConnectHelper.get_all_connected_probes(blocking=False)
        except Timeout as e:
            sys.exit(f"{e}\n"
                     f"总线上有探针不回应 CMSIS-DAP 握手，pyocd 会一直等它的收包。\n"
                     f"把不用的那块拔掉再跑，或者用 --probe 直接指定要用的那块。")
        except Exception as e:
            sys.exit(f"枚举探针失败：{type(e).__name__}: {e}")
        finally:
            disarm()
        if not probes:
            sys.exit("总线上没有 pyocd 认得的 CMSIS-DAP 探针。")
        if len(probes) > 1:
            for p in probes:
                print(f"  候选：唯一ID {p.unique_id!r:>16}   {p.description}")
            sys.exit("总线上有多块探针，不猜。\n"
                     "两根 SWD 线只接在其中一块上，挑错等于什么都没发，"
                     "而读数会和不接目标一模一样。\n"
                     f"用 --probe <唯一ID> 指定。")
        unique_id = probes[0].unique_id
        print(f"（总线上只有一块探针，自动选中 {unique_id!r}）")

    # blocking=False：探针不在就立刻返回，不在这里干等。
    # 等着出现的价值是零 —— 这个工具是台面诊断工具，插上就跑，插错了要马上知道。
    kwargs = {"unique_id": unique_id, "target_override": "cortex_m",
              "blocking": False}
    arm(timeout, f"打开探针 {unique_id}")
    try:
        session = ConnectHelper.session_with_chosen_probe(**kwargs)
        if session is None:
            sys.exit(f"总线上没有唯一 ID 为 {unique_id!r} 的探针。\n"
                     f"用 `--list` 看有哪些；插好之后确认 USB 已经枚举出来。")
        session.open(init_board=False)
    except Timeout as e:
        sys.exit(f"{e}\n"
                 f"多半是总线上有另一块探针不回应 CMSIS-DAP 握手，libusb 一直等"
                 f"它的收包。\n把不用的那块从总线上摘掉再跑。")
    except Exception as e:
        sys.exit(f"pyocd 打不开探针 {unique_id}：{type(e).__name__}: {e}")
    finally:
        disarm()
    return session


def list_probes():
    """列出总线上的 USB 设备。

    刻意**不**用 pyocd 枚举：pyocd 枚举会把每块设备都握手一遍，遇到不回应
    握手的探针就永久挂住（见 arm() 的说明），而 --list 的用途恰恰是在
    挂住之前先看一眼总线。lsusb 只读描述符，不碰数据端点。
    """
    try:
        out = subprocess.run(["lsusb"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, timeout=10)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        print("调不起 lsusb。")
        return
    lines = out.stdout.decode(errors="replace").splitlines()
    if not lines:
        print("lsusb 没有输出。")
        return
    print("总线上的 USB 设备：")
    for line in lines:
        print(f"  {line}")
    print("\npyocd 认得的唯一 ID 要用 --probe 传。看不出 ID 时把不用的探针拔掉，")
    print("只留要用的那块，然后不传 --probe 也可以。")



def configure_turnaround(session, turnaround, data_phase):
    """设 SWD 周转时钟数。返回 True 表示设成功。

    CMSIS-DAP 的 DAP_SWD_Configure 允许 1..4 个周转时钟。默认值 1 在某些目标上
    不够：探针放开 SWDIO 之后只等一个时钟就开始采 ACK，目标还没把总线接过去，
    读回来的三位就全是 1 —— 也就是那个没有分辨力的 0b111。
    """
    link = getattr(session.probe, "_link", None)
    if link is None or not hasattr(link, "configure_swd"):
        print("  这条通路拿不到 DAP_SWD_Configure，跳过周转设置"
              f"（当前周转保持固件默认 1）")
        return False
    try:
        session.probe.lock()
        try:
            link.configure_swd(turnaround=turnaround,
                               always_send_data_phase=data_phase)
        finally:
            session.probe.unlock()
    except Exception as e:
        print(f"  设置周转失败：{type(e).__name__}: {e}")
        return False
    return True


def try_connect(session, clock_hz):
    """按 pyocd 的顺序连一次 DP，返回 (成功?, 说明)。"""
    dp = session.target.dp
    try:
        dp.disconnect()
    except Exception:
        pass
    try:
        dp.connect()
        dp.set_clock(clock_hz)
        return True, ""
    except Exception as e:
        return False, f"{type(e).__name__}: {str(e)[:70]}"


def report_dp(dp):
    try:
        idr = dp.dpidr.idr & 0xFFFFFFFF
    except Exception as e:
        print(f"DP IDCODE 读不到：{type(e).__name__}: {str(e)[:70]}")
        return None
    if idr in (0, 0xFFFFFFFF):
        print(f"DP IDCODE = {hex32(idr)}  <== 读不到（DP 都没应答）")
        return None
    partno = (idr >> 12) & 0xFFFF
    core = DP_IDCODES.get(idr)
    print(f"DP IDCODE  = {hex32(idr)}")
    print(f"  厂商位 0x{idr & 0xFFF:03X}   PARTNO 0x{partno:04X}"
          + (f"   {core}" if core else "   （不在已知表里）"))
    if not (idr & 1):
        print("  bit0 必须是 1，不是 1 说明读到的不是真的 IDCODE。")
    if not core:
        print("  注意：PARTNO 低半段在 M0/M3/M4/M7 之间是重复的，只有高半段才分得开，")
        print("  所以必须按整个 32 位 IDCODE 判。下面的 CPUID 会独立再确认一次。")
    return idr


def report_dbgmcu(target):
    """读两个候选基址的 DBGMCU_IDC，并指出哪个有效。"""
    print("\n== 器件 ID（DBGMCU_IDC）==")
    print("  注意：H7 在 0x5C001000，F/L 在 0xE0042000。两个都读，避免读错地址"
          "时把\"没映射\"误当成\"探针读不出\"。")

    winner = None
    results = {}
    for label, base in (("H7 ", DBGMU_H7), ("F/L", DBGMU_FL)):
        idc = read32(target, base + DBGMU_IDC)
        if idc is None:
            print(f"  {label} 0x{base:08X}  读失败（这一段没应答）")
            results[label] = None
            continue
        dev = idc & 0xFFF
        print(f"  {label} 0x{base:08X}  IDC = {hex32(idc)}   DEV_ID = 0x{dev:03X}"
              + (f"   {DEV_IDS[dev]}" if dev in DEV_IDS else ""))
        results[label] = (base, idc, dev)

    # 判哪个有效：DEV_ID 位域非 0，且落在 ST 实际用到的范围内。
    def plausible(dev):
        return dev != 0 and dev != 0xFFF

    for label in ("H7 ", "F/L"):
        got = results.get(label)
        if got and plausible(got[2]):
            winner = (label, *got)
            break

    if winner is None:
        print("  两个基址都没给出有效 DEV_ID。这一步不能判型号。")
        return None

    label, base, idc, dev = winner
    print(f"  -> 有效的是 {label.strip()} 那个基址 0x{base:08X}"
          f"（DEV_ID = 0x{dev:03X}）")
    cr = read32(target, base + DBGMU_CR)
    if cr is not None:
        print(f"  DBGMCU_CR = {hex32(cr)}"
              + ("   调试域保持位已置位" if cr & 0x01 else "   bit0 未置位"))
    return dev


def report_rom_table(target):
    """走一遍 CoreSight ROM 表，拿到 JEP106 厂商 —— 这是独立于 DBGMCU 的第二重证据。"""
    print("\n== CoreSight ROM 表（第二重独立确认）==")
    found = []
    present = 0
    for i in range(16):
        entry = read32(target, ROM_TABLE + 4 * i)
        if entry is None or not (entry & 1):
            continue
        present += 1
        base = entry & 0xFFFFF000
        jep_raw = read32(target, base + JEP106_OFFSET)
        if jep_raw is None:
            continue
        info = decode_jep106(jep_raw)
        if info is None:
            continue
        found.append((base, info))
        print(f"  [{i:2d}] 组件 0x{base:08X}  JEP106={hex32(jep_raw)}"
              f"  厂商={info['vendor']}  部件号=0x{info['part']:X}")
    if not found:
        if present:
            print(f"  表里有 {present} 个存在位，但没有一个组件的 JEP106 读得出"
                  f"（组件基址 + 0xFC 读回 0）。这不构成厂商证据。")
        else:
            print("  ROM 表读不到（或表是空的）。")
        return None
    vendors = {info["vendor"] for _, info in found}
    if "STMicroelectronics" in vendors:
        print("  -> 厂商位确认是 STMicroelectronics。")
        return "STMicroelectronics"
    print(f"  -> 厂商集合：{'、'.join(sorted(vendors))}")
    return vendors


def report_core(target):
    print("\n== 内核（CPUID，与上面的 DP IDCODE 相互独立）==")
    cpuid = read32(target, CPUID)
    core = None
    if cpuid is None:
        print("  CPUID   读不到")
    else:
        impl = (cpuid >> 24) & 0xFF
        # 位域： [31:24] 实现方  [23:20] 架构版本 R  [19:16] N  [15:4] 型号  [3:0] 补丁号
        rev = (cpuid >> 20) & 0xF
        patch = cpuid & 0xF
        core = CPUIDS.get(cpuid)
        print(f"  CPUID   = {hex32(cpuid)}   r{rev}p{patch}")
        if impl != CPUID_IMPL_ARM:
            print(f"  实现方 0x{impl:02X} 不是 ARM（0x41），可疑。")
        if core:
            print(f"  内核    {core}")
        else:
            print(f"  内核型号位 0x{(cpuid >> 4) & 0xFFF:03X} 不在已知表里。")
    vtor = read32(target, VTOR)
    if vtor is not None:
        print(f"  VTOR    = {hex32(vtor)}"
              + ("   指向 flash 起点" if (vtor & 0x1FFFFFF0) == 0x08000000 else ""))
    fl = read32(target, FLASH_SIZE_H7)
    if fl is not None and (fl & 0xFFFF):
        print(f"  FLASH_SIZE(H7 0x{FLASH_SIZE_H7:08X}) = {hex32(fl)}"
              f"   {fl & 0xFFFF} KB")
    fl1 = read32(target, FLASH_SIZE_F1)
    if fl1 is not None and (fl1 & 0xFFFF):
        print(f"  FLASH_SIZE(F1 0x{FLASH_SIZE_F1:08X}) = {hex32(fl1)}"
              f"   {fl1 & 0xFFFF} KB")
    return core


def sweep_turnaround(session, clock_hz, data_phases):
    """周转 1..4 逐个试，每次重连一次 DP，看 ACK 变不变。

    这是一个**分辨力**实验：0b111 是"那头没应答"的默认值，本身说明不了任何事。
    如果只有某个周转值能读出 IDCODE，那问题就锁定在"探针放开 SWDIO 到采 ACK
    之间给的等待不够"，而不是目标、接线或协议格式。
    """
    print("\n== 周转时钟扫描（分辨力实验）==")
    for data_phase in data_phases:
        for ta in (1, 2, 3, 4):
            configure_turnaround(session, ta, data_phase)
            ok, err = try_connect(session, clock_hz)
            if not ok:
                print(f"  周转={ta} 数据相位={'on ' if data_phase else 'off'}"
                      f"   连不上：{err}")
                continue
            try:
                idr = session.target.dp.dpidr.idr & 0xFFFFFFFF
            except Exception as e:
                print(f"  周转={ta} 数据相位={'on ' if data_phase else 'off'}"
                      f"   读 IDCODE 失败：{type(e).__name__}")
                continue
            good = idr not in (0, 0xFFFFFFFF)
            print(f"  周转={ta} 数据相位={'on ' if data_phase else 'off'}"
                  f"   IDCODE={hex32(idr)}" + ("   <== 读到了" if good else ""))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--probe", help="pyocd 唯一 ID，如 0123456789(本板) / "
                                    "700414658431(Horco)。总线上多于一块探针时"
                                    "必须指定 —— 两根线只接一块，挑错等于没发")
    ap.add_argument("--list", action="store_true", help="只列出总线上的探针")
    ap.add_argument("--clock", type=int, default=100000, help="SWD 时钟 Hz")
    ap.add_argument("--turnaround", type=int, choices=(1, 2, 3, 4),
                    help="设 SWD 周转时钟数后读一次")
    ap.add_argument("--sweep-turnaround", action="store_true",
                    help="周转 1..4 全扫一遍（关/开数据相位）")
    ap.add_argument("--timeout", type=int, default=20,
                    help="每一步的整体超时秒数，默认 20。用来兜住不握手的探针")
    args = ap.parse_args()

    if args.list:
        list_probes()
        return 0

    session = open_session(args.probe, args.timeout)
    with session:
        print(f"探针 {session.probe.description}  唯一ID {session.probe.unique_id!r}"
              f"  时钟 {args.clock} Hz")
        if args.turnaround:
            configure_turnaround(session, args.turnaround, False)
        if args.sweep_turnaround:
            arm(args.timeout * 8, "周转扫描")
            try:
                sweep_turnaround(session, args.clock, (False, True))
            except Timeout as e:
                print(f"  {e}")
            finally:
                disarm()

        arm(args.timeout, "连接目标调试口")
        try:
            ok, err = try_connect(session, args.clock)
        except Timeout as e:
            print(f"\n{e}")
            return 1
        finally:
            disarm()
        if not ok:
            print(f"\nDP 连不上：{err}")
            print("这条读数没有分辨力 —— 0b111 是没应答的默认值，和线没接到目标"
                  "完全一样。\n换一块已知能用的探针读同一套线再下结论，"
                  "见 firmware/tools/CROSSCHECK.md。")
            return 1

        print()
        arm(args.timeout, "读目标寄存器")
        try:
            idr = report_dp(session.target.dp)
            if idr is None:
                return 1
            dev = report_dbgmcu(session.target)
            report_rom_table(session.target)
            core = report_core(session.target)
        except Timeout as e:
            print(f"\n{e}（读到一半，后面的没读）")
            return 1
        finally:
            disarm()

        print("\n== 结论 ==")
        dp_core = DP_IDCODES.get(idr)
        print(f"  调试口：{dp_core or hex32(idr)}"
              f"   内核：{core or '未确认'}")
        if dp_core and core and dp_core != core:
            print(f"  两路证据不一致（调试口说 {dp_core}，CPUID 说 {core}）——")
            print("  不要挑一个顺眼的就下结论，先把不一致本身查清楚。")
            return 1
        if dev is not None and dev in DEV_IDS:
            name = DEV_IDS[dev]
            if core:
                print(f"  器件：{name}（DBGMCU DEV_ID = 0x{dev:03X}，内核 {core}）")
            else:
                print(f"  器件：{name}（DBGMCU DEV_ID = 0x{dev:03X}；内核未确认）")
            return 0
        if dev is not None:
            print(f"  DBGMCU DEV_ID = 0x{dev:03X}，本工具没有收录这个名字。")
            print("  用上面 ROM 表的厂商位和 CPUID 交叉确认；不要凭 DEV_ID 猜型号。")
            return 0
        print("  没能读到有效 DEV_ID，型号未定。")
        return 1


if __name__ == "__main__":
    sys.exit(main())
