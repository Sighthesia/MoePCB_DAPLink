export const hex = (a: Uint8Array) =>
  Array.from(a, (n) => n.toString(16).padStart(2, "0"))
    .join("")
    .toUpperCase();
export function identity(a: Uint8Array) {
  const id = hex(a.slice(2, 8));
  if (
    a[0] !== 100 ||
    a[1] !== 1 ||
    id.length !== 12 ||
    ["000000000000", "FFFFFFFFFFFF", "0123456789AB"].includes(id)
  )
    throw Error("未识别到有效的 MoePCB 身份，请检查固件。");
  return id;
}
export function verifyLight(a: Uint8Array, p: number, b: number) {
  if (
    a[0] !== 101 ||
    a[1] !== 1 ||
    !(a[2] < 7 && a[3] < 4) ||
    (p !== 255 && p !== a[2]) ||
    (b !== 255 && b !== a[3])
  )
    throw Error("设备拒绝操作或返回的灯效不符。蓝牙控制时请按住实体键。");
}
export const valid = (p: number[]) =>
  p.length === 6 &&
  p.every((n, i) => Number.isInteger(n) && n >= 0 && n < [7, 4, 2, 2, 2, 2][i]);
export class Board {
  get variant(): "Cirno" | "Reimu" | undefined {
    const match = this.device.productName?.match(
      /^(cirno|reimu)(?:moepcb)?[ _-]+(?:cmsis-dap|daplink)$/i,
    );
    return match
      ? match[1].toLowerCase() === "cirno"
        ? "Cirno"
        : "Reimu"
      : undefined;
  }
  id = "";
  version = "";
  capabilities = 0;
  preview = false;
  mode = 0;
  constructor(public device: HIDDevice) {}
  static async connect() {
    if (!navigator.hid)
      throw Error(
        "USB 配置请使用桌面版 Chrome 或 Edge，通过 HTTPS 或 localhost 打开。",
      );
    const [d] = await navigator.hid.requestDevice({
      filters: [{ vendorId: 0x1a86, productId: 0x8019, usagePage: 0xff00 }],
    });
    if (!d) throw Error("已取消连接");
    const board = new Board(d);
    // Legacy Reimu has no Cirno preference protocol. Recognize an explicit
    // product label, but never send a Cirno vendor command to this device.
    if (board.variant === "Reimu") return { board, prefs: null };
    if (!board.variant)
      throw Error("无法确认板型，请手动选择预览。通用固件不支持网页写入。");
    try {
      await d.open();
      board.id = identity(await board.vendor(34));
      const info = await board.exchange([0, 4]);
      if (info[0] > info.length - 1) throw Error("版本应答异常");
      board.version = new TextDecoder()
        .decode(info.slice(1, 1 + info[0]))
        .replaceAll("\0", "");
      return { board, prefs: await board.read() };
    } catch (e) {
      await board.close();
      throw e;
    }
  }
  async close() {
    if (this.device.opened) await this.device.close().catch(() => {});
  }
  private async exchange(cmd: number[]) {
    const d = this.device;
    if (!d.opened) throw Error("连接已释放，请重新连接");
    const buf = new Uint8Array(64);
    buf.set(cmd);
    let stop = () => {};
    try {
      return await new Promise<Uint8Array>((resolve, reject) => {
        const timer = setTimeout(
          () => reject(Error("应答超时，执行结果未知，请重连读取。")),
          2500,
        );
        function receive(e: HIDInputReportEvent) {
          const a = new Uint8Array(
            e.data.buffer,
            e.data.byteOffset,
            e.data.byteLength,
          );
          if (
            e.reportId !== 0 ||
            a.length > 64 ||
            a.length < 2 ||
            a[0] !== cmd[0]
          )
            reject(Error("报告不符，请退出其他调试工具再试"));
          else resolve(a.slice(1));
        }
        stop = () => {
          clearTimeout(timer);
          d.removeEventListener("inputreport", receive);
        };
        d.addEventListener("inputreport", receive);
        d.sendReport(0, buf).catch(reject);
      });
    } catch (e) {
      await this.close();
      throw e;
    } finally {
      stop();
    }
  }
  private vendor(...bytes: number[]) {
    return this.exchange([128, ...bytes]);
  }
  private async check() {
    if (identity(await this.vendor(34)) !== this.id) {
      await this.close();
      throw Error("设备身份已变化，已停止操作");
    }
  }
  async read(op = 37, ...args: number[]) {
    const a = await this.vendor(op, ...args);
    if (a[0] !== 103 || a[1] !== 1 || a[12] !== op)
      throw Error("需要支持网页配置的新版 MoePCB 固件");
    if (a[2] !== 1)
      throw Error(
        [
          "写入拒绝",
          "",
          "请先退出板上菜单",
          "设置无效",
          "板上设置已变化，请重新读取",
          "蓝牙切换失败",
          "写入失败，请重新检查设备",
        ][a[2]] || "未知状态",
      );
    const p = Array.from(a.slice(3, 9));
    if (!valid(p)) throw Error("板上配置异常");
    this.preview = !!a[9];
    this.mode = a[10];
    this.capabilities = a[11];
    return p;
  }
  async save(before: number[], after: number[]) {
    if (!valid(before) || !valid(after)) throw Error("偏好设置无效");
    await this.check();
    await this.read(38, 165, 1, ...before, ...after);
    const actual = await this.read();
    if (String(actual) !== String(after)) throw Error("回读不一致，请重新读取");
    return actual;
  }
  async light(p = 255, b = 255) {
    await this.check();
    const locate = p === 255 && b === 255;
    verifyLight(await this.vendor(35, 165, 1, p, b, +locate), p, b);
    if (!locate) this.preview = true;
  }
  async restore() {
    await this.check();
    return this.read(39);
  }
  async sequence(data: Uint8Array) {
    await this.check();
    const a = await this.vendor(40, 165, 1, ...data);
    if (a[0] !== 104 || a[1] !== 1)
      throw Error("未能播放，请关闭板上菜单并检查固件");
  }
  async nearby() {
    const a = await this.vendor(36);
    if (a.length < 30 || a[0] !== 102) throw Error("不支持发现遥测");
    return a[2]
      ? hex(a.slice(4, 10)) +
          " · 更新 " +
          new DataView(a.buffer).getUint32(14, true) +
          " 次"
      : "未发现伙伴";
  }
  async pads() {
    const a = await this.vendor(17);
    if (a.length < 26 || a[0] !== 1 || a[1] !== 3)
      throw Error("触摸遥测不可用");
    const v = new DataView(a.buffer);
    return ["裙", "胸", "头"]
      .map((name, i) => name + " Δ " + v.getInt16(6 + i * 8, true))
      .join("　");
  }
}
