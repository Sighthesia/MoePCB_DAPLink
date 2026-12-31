/* WebHID & Web Bluetooth OTA firmware updater for MoePCB Bootloader/App.
 *
 * Matches firmware/dap/moepcb_ota.c:
 *   USB WebHID: [0x80, 0x29, op, ...] -> [0x80, 0x69, status, op, ...]
 *   BLE NUS:    COMMAND [0x32, op, ...] -> COMMAND_RESPONSE [0x69, status, op, ...]
 */

const OTA_RSP_MAGIC = 0x69;
const OTA_AUTH_MAGIC = 0xa5;
const OTA_OP_INFO = 0x00;
const OTA_OP_BEGIN = 0x01;
const OTA_OP_DATA = 0x02;
const OTA_OP_COMMIT = 0x03;
const OTA_OP_REBOOT = 0x05;

const STATUS_MSG = [
  "OK",
  "参数无效",
  "板型不匹配（Cirno/Reimu 不能混刷）",
  "固件体积超过 224 KiB 分区上限",
  "OTA 会话未启动",
  "写入偏移不连续",
  "Flash 擦写失败",
  "Flash CRC-32 校验失败",
  "固件入口无效",
  "固件不支持此命令",
];

const NUS_SVC = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
const NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
const NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

export interface OtaInfo {
  proto: number;
  mode: "app" | "bootloader";
  boardId: number;
  boardName: string;
  state: number;
  slotSize: number;
  maxChunk: number;
}

export function crc32(data: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < data.length; i++) {
    c ^= data[i];
    for (let b = 0; b < 8; b++) {
      c = (c & 1) ? ((c >>> 1) ^ 0xedb88320) : (c >>> 1);
    }
  }
  return (c ^ 0xffffffff) >>> 0;
}

function crc16Ccitt(data: Uint8Array): number {
  let c = 0xffff;
  for (let i = 0; i < data.length; i++) {
    c ^= data[i] << 8;
    for (let j = 0; j < 8; j++) {
      c = ((c << 1) ^ (c & 0x8000 ? 0x1021 : 0)) & 0xffff;
    }
  }
  return c;
}

function u32le(v: number): number[] {
  return [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
}

function checkStatus(rsp: Uint8Array, label: string) {
  if (rsp.length < 3 || rsp[0] !== OTA_RSP_MAGIC) {
    throw Error(`${label}：设备未返回有效 OTA 应答（请确认已刷入 Bootloader 版固件）`);
  }
  if (rsp[1] !== 0) {
    throw Error(`${label}失败：${STATUS_MSG[rsp[1]] ?? `状态码 ${rsp[1]}`}`);
  }
}

function parseInfo(rsp: Uint8Array): OtaInfo {
  checkStatus(rsp, "读取 OTA 信息");
  if (rsp.length < 21) throw Error("OTA 信息应答长度不足");
  const dv = new DataView(rsp.buffer, rsp.byteOffset, rsp.byteLength);
  const boardId = rsp[5];
  return {
    proto: rsp[3],
    mode: rsp[4] === 1 ? "bootloader" : "app",
    boardId,
    boardName: boardId === 2 ? "Reimu" : boardId === 1 ? "Cirno" : `Board#${boardId}`,
    state: rsp[6],
    slotSize: dv.getUint32(7, true),
    maxChunk: dv.getUint16(11, true),
  };
}

type OtaExchange = (payload: Uint8Array) => Promise<Uint8Array>;

async function runOta(
  exchange: OtaExchange,
  firmware: Uint8Array,
  onProgress?: (done: number, total: number, stage: string) => void,
): Promise<OtaInfo> {
  const info = parseInfo(await exchange(new Uint8Array([OTA_OP_INFO])));
  if (firmware.length === 0 || firmware.length > info.slotSize) {
    throw Error(`固件大小 ${firmware.length} B 超出分区上限 ${info.slotSize} B`);
  }
  const sum = crc32(firmware);
  onProgress?.(0, firmware.length, `${info.boardName} (${info.mode === "bootloader" ? "Bootloader 直刷" : "Slot B 暂存"})`);

  const beginReq = new Uint8Array([
    OTA_OP_BEGIN,
    OTA_AUTH_MAGIC,
    info.boardId,
    ...u32le(firmware.length),
    ...u32le(sum),
  ]);
  checkStatus(await exchange(beginReq), "启动 OTA");

  const chunk = Math.max(4, info.maxChunk);
  for (let off = 0; off < firmware.length; off += chunk) {
    const part = firmware.subarray(off, Math.min(off + chunk, firmware.length));
    const req = new Uint8Array(6 + part.length);
    req[0] = OTA_OP_DATA;
    req.set(u32le(off), 1);
    req[5] = part.length;
    req.set(part, 6);
    checkStatus(await exchange(req), `写入偏移 ${off}`);
    onProgress?.(off + part.length, firmware.length, "写入中");
  }

  onProgress?.(firmware.length, firmware.length, "校验 CRC-32");
  const commitReq = new Uint8Array([OTA_OP_COMMIT, ...u32le(firmware.length), ...u32le(sum)]);
  checkStatus(await exchange(commitReq), "校验提交");

  onProgress?.(firmware.length, firmware.length, "正在重启生效");
  checkStatus(
    await exchange(new Uint8Array([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 0])),
    "触发重启",
  );
  return info;
}

export async function otaFlashOverUsb(
  firmware: Uint8Array,
  onProgress?: (done: number, total: number, stage: string) => void,
): Promise<OtaInfo> {
  if (!navigator.hid) {
    throw Error("USB 固件更新需要桌面版 Chrome 或 Edge（HTTPS / localhost）。");
  }
  const [dev] = await navigator.hid.requestDevice({
    filters: [{ vendorId: 0x1a86, productId: 0x8019, usagePage: 0xff00 }],
  });
  if (!dev) throw Error("已取消选择 USB 设备");
  if (!dev.opened) await dev.open();

  const exchange: OtaExchange = async (payload) => {
    const out = new Uint8Array(64);
    out[0] = 0x80;
    out[1] = 0x29;
    out.set(payload, 2);
    let stop = () => {};
    try {
      return await new Promise<Uint8Array>((resolve, reject) => {
        const timer = setTimeout(() => reject(Error("USB OTA 应答超时")), 3000);
        function onReport(e: HIDInputReportEvent) {
          const a = new Uint8Array(e.data.buffer, e.data.byteOffset, e.data.byteLength);
          if (e.reportId !== 0 || a.length < 4 || a[0] !== 0x80) return;
          resolve(a.slice(1));
        }
        stop = () => {
          clearTimeout(timer);
          dev.removeEventListener("inputreport", onReport);
        };
        dev.addEventListener("inputreport", onReport);
        dev.sendReport(0, out).catch(reject);
      });
    } finally {
      stop();
    }
  };

  try {
    return await runOta(exchange, firmware, onProgress);
  } finally {
    await dev.close().catch(() => {});
  }
}

export async function otaFlashOverBle(
  firmware: Uint8Array,
  onProgress?: (done: number, total: number, stage: string) => void,
): Promise<OtaInfo> {
  if (!navigator.bluetooth) {
    throw Error("当前浏览器不支持 Web Bluetooth，请改用 USB 更新。");
  }
  const dev = await navigator.bluetooth.requestDevice({
    filters: [{ services: [NUS_SVC] }],
  });
  const gatt = await dev.gatt!.connect();
  let seq = 0;

  try {
    const svc = await gatt.getPrimaryService(NUS_SVC);
    const rx = await svc.getCharacteristic(NUS_RX);
    const tx = await svc.getCharacteristic(NUS_TX);
    await tx.startNotifications();

    const exchange: OtaExchange = async (payload) => {
      const cmd = new Uint8Array(1 + payload.length);
      cmd[0] = 0x32;
      cmd.set(payload, 1);
      const curSeq = seq & 0xff;
      const flags = seq === 0 ? 0x81 : 0x01;
      seq = (seq + 1) & 0xff;

      const body = new Uint8Array(6 + cmd.length);
      body[0] = 1;
      body[1] = 0x10;
      body[2] = flags;
      body[3] = curSeq;
      body[4] = cmd.length & 0xff;
      body[5] = (cmd.length >>> 8) & 0xff;
      body.set(cmd, 6);
      const sum = crc16Ccitt(body);
      const frame = new Uint8Array(4 + body.length);
      frame[0] = 0x4d;
      frame[1] = 0x50;
      frame.set(body, 2);
      frame[frame.length - 2] = sum & 0xff;
      frame[frame.length - 1] = (sum >>> 8) & 0xff;

      let stop = () => {};
      try {
        const waitReply = new Promise<Uint8Array>((resolve, reject) => {
          const buf: number[] = [];
          const timer = setTimeout(() => reject(Error("蓝牙 OTA 应答超时")), 8000);
          function onNotify() {
            const v = tx.value!;
            buf.push(...new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
            while (buf.length >= 10) {
              if (buf[0] !== 0x4d || buf[1] !== 0x50 || buf[2] !== 1) {
                buf.shift();
                continue;
              }
              const len = 10 + buf[6] + 256 * buf[7];
              if (len > 202) {
                buf.shift();
                continue;
              }
              if (buf.length < len) return;
              const f = new Uint8Array(buf.splice(0, len));
              const gotCrc = f[len - 2] + 256 * f[len - 1];
              if (crc16Ccitt(f.subarray(2, len - 2)) !== gotCrc) {
                return reject(Error("蓝牙帧 CRC 校验失败"));
              }
              if (f[5] !== curSeq || f[3] !== 0x11) continue;
              if (f[4] & 6) return reject(Error("设备拒绝蓝牙 OTA 请求"));
              resolve(f.subarray(8, len - 2));
            }
          }
          stop = () => {
            clearTimeout(timer);
            tx.removeEventListener("characteristicvaluechanged", onNotify);
          };
          tx.addEventListener("characteristicvaluechanged", onNotify);
        });

        for (let off = 0; off < frame.length; off += 20) {
          const slice = frame.subarray(off, Math.min(off + 20, frame.length));
          const isLast = off + 20 >= frame.length;
          if (!isLast && typeof rx.writeValueWithoutResponse === "function") {
            await rx.writeValueWithoutResponse(slice);
          } else {
            await rx.writeValueWithResponse(slice);
          }
        }
        return await waitReply;
      } finally {
        stop();
      }
    };

    return await runOta(exchange, firmware, onProgress);
  } finally {
    gatt.disconnect();
  }
}
