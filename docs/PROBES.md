# 探针矩阵与使用规则

> 当前状态见 `docs/CURRENT_STATE.md`。

---

## 1. 矩阵

| 探针 | VID:PID | Serial | pyocd | OpenOCD | 备注 |
|---|---|---|---|---|---|
| **本仓库 ReimuMoePCB** | `1a86:8019` | `0123456789`（固定） | ✅ 23/23 | ✅ 5/5 | 当前测试对象 |
| Horco（新，判决基准） | `faed:4873` | **每次插拔都变**（本轮 `88cc9289`） | ✅ 20/20 | ✅ | 取基线用这块 |
| Horco（旧） | `faed:4870` | `700414658431` | ❌ | ❌ | 被 Windows 虚拟机 USB 直通占用，主机侧永远 claim 不上 |
| XRDAP | `0d28:2040` | `XRUSB-DEMO-...` | ❌ | ✅ | 历史参考探针。pyocd 不驱动它（CMSIS-DAPv2 接口无接口名字符串，且 VID/PID 表缺 `0x2040`） |

**Horco 的 pyocd 路径已实测可用。** 旧文档「参考探针只能用 OpenOCD，不要用 pyocd」只对 XRDAP 成立，对 Horco 不成立。

---

## 2. 规则一：序列号必须动态取

Horco 的 serial **每次插拔都变**。不要写死。

```bash
pyocd list
```

解析时**按整字段取，不要用定长正则**：

```bash
# 对：先锁定厂商行，再取 CMSIS-DAP 之后的整字段
SERIAL=$(pyocd list | awk '/wch\.cn/ {for(i=1;i<=NF;i++) if($i=="CMSIS-DAP"){print $(i+1); exit}}')
```

> 历史教训：用 `grep -oE '[0-9a-f]{8}'` 会把 `700414658431` 截成 `70041465`，导致 20/20 轮全部 `Unable to claim interface` 的作废结果。
> 另注意探针名可能占两个词（`Horco Horco`），按 `$1` 取名字会取空。

OpenOCD 必须显式锁定：

```
-c "adapter serial 0123456789"
```

不写的话 OpenOCD 自动挑第一块 —— 2026-10-01 它挑的是本探针，读数毫无意义。

---

## 3. 规则二：一次只有一个驱动源

**两块 CMSIS-DAP 探针的 SWD 线不能同时接在同一对线上。** 两个推挽并联，读数全废且**不报错**，只会给出一个假的 `0b111`。

最省事的做法：**对照时把另一块探针的 USB 整个拔掉**。

> 2026-10-01 教训：XRDAP 几分钟前还读得出 `0x20036450`，插上本探针后它也开始 `cannot read IDR` —— 那次对照整个作废。
> 「线留在另一块板上」和「探针真坏了」读数完全一样，无法从结果区分。

---

## 4. 规则三：每轮前查残留进程

```bash
ps -eo pid,comm,args | grep -Ei "openocd|pyocd" | grep -v grep
```

- 有残留 → **先报告，不要擅自杀外部进程**
- 启动长时工具必须用 `timeout -k`（`-k` 才是真杀 SIGKILL），超时后立刻复查

> `Unable to claim interface for probe ...` 是一个**看起来像硬件故障**的错误，实际常常只是「有人正拿着它」。上一条工具留下的进程会污染后面一整批测量，而这批测量读数高度一致（都失败）—— **一致性本身就是伪装**。

---

## 5. 规则四：先证明通道能给出正确结果

引入任何新仪器/新接口/新探针，先让它在已知能通的目标上读出合法 IDCODE，再对问题下结论。

```bash
# pyocd 路径（attach，不 halt，只读）
timeout -k 10 90 pyocd cmd -u <SERIAL> -t stm32h750xx -f 100000 -M attach \
  -c "readdp 0x00" -c "read32 0x5C001000"
```

期望 `DP register 0x0 = 0x6ba02477` 与 `5c001000: 20036450`。

pyocd 0.45.1 里 `readdp 0x00` 就是读 DPIDR（DP 偏移 0x00），`read32` 读内存。**不要用自研 `dap_probe.py` 的失败读数当硬件结论** —— 它是本项目自己写的，读数默认不可信。

---

## 6. 相关

- `docs/CURRENT_STATE.md` —— 当前状态
- `docs/FLASH.md` —— 烧录
- `firmware/tools/CROSSCHECK.md` —— 换探针对照的完整流程
- `firmware/tools/ref_probe.py` —— 参考探针客户端
- `firmware/tools/target_ident.py` —— 认型号（探针无关，换探针只改 `--probe`）