import { identity, verifyLight } from "./device";
const uuid = (n: number) => "6e40000" + n + "-b5a3-f393-e0a9-e50e24dcca9e";
function crc(a: number[]) {
  let c = 65535;
  for (const n of a) {
    c ^= n << 8;
    for (let j = 0; j < 8; j++) c = ((c << 1) ^ (c & 32768 ? 4129 : 0)) & 65535;
  }
  return c;
}
export async function radio(
  target?: BluetoothDevice,
  id?: string,
  p = 255,
  b = 255,
) {
  if (!navigator.bluetooth) throw Error("当前浏览器不支持蓝牙，请使用 USB。");
  const device =
    target ??
    (await navigator.bluetooth.requestDevice({
      filters: [{ services: [uuid(1)] }],
    }));
  const g = device.gatt!;
  try {
    const svc = await (await g.connect()).getPrimaryService(uuid(1));
    const rx = await svc.getCharacteristic(uuid(2)),
      tx = await svc.getCharacteristic(uuid(3));
    await tx.startNotifications();
    async function send(seq: number, cmd: number[]) {
      const a = [1, 16, seq ? 1 : 129, seq, cmd.length, 0, ...cmd],
        sum = crc(a);
      let stop = () => {};
      try {
        return await new Promise<Uint8Array>((resolve, reject) => {
          let buf: number[] = [];
          const timer = setTimeout(
            () => reject(Error("蓝牙超时，请检查设备状态")),
            4000,
          );
          function input() {
            const v = tx.value!;
            buf.push(...new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
            while (buf.length >= 8) {
              const len = 10 + buf[6] + 256 * buf[7];
              if (len > 202 || buf[0] !== 77 || buf[1] !== 80 || buf[2] !== 1)
                return reject(Error("蓝牙帧异常"));
              if (buf.length < len) return;
              const frame = buf.splice(0, len);
              if (
                crc(frame.slice(2, -2)) !==
                frame[len - 2] + 256 * frame[len - 1]
              )
                return reject(Error("蓝牙校验失败"));
              if (frame[5] !== seq || frame[3] !== 17) continue;
              if (frame[4] & 6) return reject(Error("设备拒绝请求"));
              resolve(new Uint8Array(frame.slice(8, -2)));
            }
          }
          stop = () => {
            clearTimeout(timer);
            tx.removeEventListener("characteristicvaluechanged", input);
          };
          tx.addEventListener("characteristicvaluechanged", input);
          rx.writeValueWithResponse(
            new Uint8Array([77, 80, ...a, sum & 255, sum >> 8]),
          ).catch(reject);
        });
      } finally {
        stop();
      }
    }
    const actual = identity(await send(0, [49]));
    if (target) {
      if (actual !== id) throw Error("伙伴身份已改变");
      verifyLight(
        await send(1, [48, 1, p, b, +(p === 255 && b === 255)]),
        p,
        b,
      );
    }
    return { device, id: actual };
  } finally {
    g.disconnect();
  }
}
