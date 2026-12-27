import { expect, test } from "@playwright/test";
test("responsive preview, touch, presets and offline boot", async ({
  page,
  context,
}, info) => {
  const errors: string[] = [];
  page.on("pageerror", (e) => errors.push(e.message));
  await page.goto("./");
  await expect(page.locator(".board")).toHaveCount(0);
  await page.screenshot({
    path: info.outputPath("welcome.png"),
    fullPage: true,
  });
  await page.locator(".chooser .Cirno").click();
  await expect(page.locator(".board i").first()).toHaveAttribute(
    "style",
    /opacity/,
  );
  await page.screenshot({
    path: info.outputPath("desktop.png"),
    fullPage: true,
  });
  await page.getByLabel("摸头切亮度").click();
  await expect(page.getByText("明亮")).toHaveAttribute("aria-pressed", "true");
  await page.getByLabel("裙摆切灯效").click();
  await page.getByText("阶梯冰晶").click();
  await page.getByText("星光驻留").click();
  await page.getByText("收藏", { exact: true }).click();
  await page.setViewportSize({ width: 390, height: 844 });
  for (const name of ["灯光", "伙伴", "工具", "设置", "我的设备"]) {
    await page.locator("nav").getByText(name).click();
    expect(
      await page.evaluate(() => document.documentElement.scrollWidth),
    ).toBe(390);
  }
  await page.screenshot({
    path: info.outputPath("mobile.png"),
    fullPage: true,
  });
  await page.evaluate(async () => {
    await navigator.serviceWorker.ready;
  });
  await context.setOffline(true);
  await page.reload();
  await expect(page.locator(".board")).toHaveCount(0);
  await page.locator(".chooser .Cirno").click();
  await expect(page.locator(".board i").first()).toHaveAttribute(
    "style",
    /opacity/,
  );
  await page.locator("nav").getByText("灯光").click();
  await expect(page.getByText("星光驻留 · 3 档")).toBeVisible();
  expect(errors).toEqual([]);
});
test("USB reports, volatile playback, save verification, identity mismatch", async ({
  page,
}, info) => {
  await page.addInitScript(() => {
    const hid = new EventTarget();
    let prefs = [2, 1, 1, 1, 0, 0],
      preview = false;
    const mock = ((window as any).mock = {
      writes: 0,
      swapped: false,
      sequence: [],
      opened: false,
    });
    class Device extends EventTarget {
      productName = "Cirno CMSIS-DAP";
      get opened() {
        return mock.opened;
      }
      async open() {
        mock.opened = true;
      }
      async close() {
        mock.opened = false;
      }
      async sendReport(id: number, bytes: Uint8Array) {
        if (id !== 0 || bytes.length !== 64) throw Error("unexpected report");
        const [cmd, op, ...args] = bytes;
        let response: number[] = [];
        if (cmd === 0 && op === 4) response = [3, 97, 98, 99];
        else if (cmd !== 128) throw Error("unexpected command");
        else if (op === 34)
          response = [100, 1, 1, 2, 3, 4, 5, mock.swapped ? 9 : 6];
        else if (op === 35) {
          if (args[0] !== 165 || args[1] !== 1)
            throw Error("bad lighting packet");
          preview = true;
          mock.light = args.slice(2, 5);
          response = [
            101,
            1,
            args[2] === 255 ? prefs[0] : args[2],
            args[3] === 255 ? prefs[1] : args[3],
          ];
        } else if (op === 40) {
          mock.sequence = args.slice(2, 52);
          response = [104, 1];
        } else if ([37, 38, 39].includes(op)) {
          if (op === 38) {
            if (
              args[0] !== 165 ||
              args[1] !== 1 ||
              String(args.slice(2, 8)) !== String(prefs)
            )
              throw Error("bad compare");
            mock.writes++;
            prefs = args.slice(8, 14);
            preview = false;
          }
          if (op === 39) preview = false;
          response = [103, 1, 1, ...prefs, +preview, 0, 7, op];
        } else throw Error("unexpected subcommand");
        const data = new DataView(new Uint8Array([cmd, ...response]).buffer);
        this.dispatchEvent(
          Object.assign(new Event("inputreport"), { reportId: 0, data }),
        );
      }
    }
    Object.assign(hid, { requestDevice: async () => [new Device()] });
    Object.defineProperty(navigator, "hid", { value: hid });
  });
  await page.goto("./");
  await page.getByText("连接 USB 设备").click();
  await expect(page.getByText("彩虹漫游")).toBeVisible();
  await page.getByText("明亮").click();
  await page.getByText("实机预览").click();
  await expect(page.getByText("恢复设置")).toBeVisible();
  expect(await page.evaluate(() => (window as any).mock.light)).toEqual([
    255, 2, 0,
  ]);
  await page.getByText("保存到设备").click();
  await expect(page.getByText("已保存并回读确认")).toBeVisible();
  await page.locator("nav").getByText("灯光").click();
  await page.getByText("自定义动画").click();
  await page.getByText("复制帧").click();
  await page.getByText("实机播放约 30 秒").click();
  await expect(page.getByText("设备已开始播放")).toBeVisible();
  expect(await page.evaluate(() => (window as any).mock.sequence[0])).toBe(3);
  await page.screenshot({
    path: info.outputPath("editor.png"),
    fullPage: true,
  });
  await page.locator("nav").getByText("我的设备").click();
  await page.getByText("微光").click();
  await page.evaluate(() => {
    (window as any).mock.swapped = true;
  });
  await page.getByText("保存到设备").click();
  await expect(page.getByText(/身份已变化/)).toBeVisible();
  expect(await page.evaluate(() => (window as any).mock.writes)).toBe(1);
});
test("real firmware WASM renders all styles and verifies RGB565 interpolation", async ({
  page,
}) => {
  await page.goto("./");
  const result = await page.evaluate(async () => {
    const mod = await WebAssembly.compile(
      await (await fetch("./effects.wasm")).arrayBuffer(),
    );
    const counts = [];
    for (let i = 0; i < 7; i++) {
      const e = new WebAssembly.Instance(mod).exports as any;
      e.LED_Animation_Init();
      e.LED_Animation_SetPattern(i);
      const frames = new Set();
      for (let j = 0; j < 600; j++)
        frames.add(String(new Uint8Array(e.memory.buffer, e.step(), 18)));
      counts.push(frames.size);
    }
    const e = new WebAssembly.Instance(mod).exports as any;
    e.LED_Animation_Init();
    const addr = e.sequence();
    new Uint8Array(e.memory.buffer, addr, 50).set([2, 20, 0, 248]);
    e.LED_Animation_WebSequence(addr);
    const rgb = Array.from(
      { length: 21 },
      () => new Uint8Array(e.memory.buffer, e.step(), 18)[0],
    );
    return { counts, rgb };
  });
  expect(result.counts.every((c) => c > 100)).toBe(true);
  expect([result.rgb[0], result.rgb[10], result.rgb[20]]).toEqual([64, 32, 0]);
});
test("BLE fragmented replies, identity and release after each command", async ({
  page,
}) => {
  await page.addInitScript(() => {
    const state = ((window as any).ble = { calls: [], closed: 0 });
    const tx = Object.assign(new EventTarget(), {
      value: new DataView(new ArrayBuffer(0)),
      async startNotifications() {},
    });
    const rx = {
      async writeValueWithResponse(data: Uint8Array) {
        const seq = data[5],
          op = data[8];
        state.calls.push(op);
        const payload =
          op === 49 ? [100, 1, 1, 2, 3, 4, 5, 6] : [101, 1, data[10], data[11]];
        const bytes = [1, 17, 0, seq, payload.length, 0, ...payload];
        let sum = 65535;
        for (const x of bytes) {
          sum ^= x << 8;
          for (let j = 0; j < 8; j++)
            sum = (sum & 32768 ? 0x1021 : 0) ^ ((sum << 1) & 65535);
        }
        const frame = new Uint8Array([77, 80, ...bytes, sum & 255, sum >> 8]);
        for (const a of [frame.slice(0, 5), frame.slice(5)]) {
          tx.value = new DataView(a.buffer);
          tx.dispatchEvent(new Event("characteristicvaluechanged"));
        }
      },
    };
    const gatt = {
      async connect() {
        return this;
      },
      async getPrimaryService() {
        return {
          async getCharacteristic(id: string) {
            return id.startsWith("6e400002") ? rx : tx;
          },
        };
      },
      disconnect() {
        state.closed++;
      },
    };
    Object.defineProperty(navigator, "bluetooth", {
      value: { requestDevice: async () => ({ gatt }) },
    });
  });
  await page.goto("./");
  await page.locator(".chooser .Cirno").click();
  await page.getByText("伙伴", { exact: true }).click();
  await page.getByText("选择蓝牙设备").click();
  await page.getByText("发送当前灯效").click();
  await expect(page.getByText("蓝牙设备已确认")).toBeVisible();
  expect(await page.evaluate(() => (window as any).ble)).toEqual({
    calls: [49, 49, 48],
    closed: 2,
  });
});

test("wrong USB reply releases interface without retry or write", async ({
  page,
}) => {
  await page.addInitScript(() => {
    const test = ((window as any).usb = { reports: 0, closed: false });
    const d = Object.assign(new EventTarget(), {
      productName: "Cirno CMSIS-DAP",
      opened: true,
      open: async () => {},
      close: async () => {
        test.closed = true;
      },
      sendReport: async () => {
        test.reports++;
        d.dispatchEvent(
          Object.assign(new Event("inputreport"), {
            reportId: 1,
            data: new DataView(new ArrayBuffer(64)),
          }),
        );
      },
    });
    Object.defineProperty(navigator, "hid", {
      value: Object.assign(new EventTarget(), {
        requestDevice: async () => [d],
      }),
    });
  });
  await page.goto("./");
  await page.getByText("连接 USB 设备").click();
  await expect(page.getByText(/报告不符/)).toBeVisible();
  expect(await page.evaluate(() => (window as any).usb)).toEqual({
    reports: 1,
    closed: true,
  });
});
test("serial terminal sends CRLF, releases on navigation and MIDI emits note off", async ({
  page,
}) => {
  await page.addInitScript(() => {
    const state = ((window as any).instruments = {
      line: "",
      closed: false,
      events: [],
    });
    const port = {
      async open() {},
      async close() {
        state.closed = true;
      },
      readable: new ReadableStream({
        start(c) {
          c.enqueue(new TextEncoder().encode("Ready"));
        },
      }),
      writable: new WritableStream({
        write(data) {
          state.line = new TextDecoder().decode(data);
        },
      }),
    };
    Object.defineProperty(navigator, "serial", {
      value: { requestPort: async () => port },
    });
    Object.defineProperty(navigator, "requestMIDIAccess", {
      value: async () => ({
        outputs: new Map([
          [
            1,
            {
              name: "Cirno MIDI",
              id: "1",
              send(bytes: number[]) {
                state.events.push(bytes);
              },
            },
          ],
        ]),
      }),
    });
  });
  await page.goto("./");
  await page.locator("nav").getByText("工具").click();
  await page.getByText("打开串口").click();
  await expect(page.locator("pre")).toHaveText("Ready");
  await page.getByLabel("发送内容").fill("ping");
  await page.getByText("发送", { exact: true }).click();
  await page.getByText("选择输出端口").click();
  await page.getByText("C", { exact: true }).click();
  await page.locator("nav").getByText("设置").click();
  await expect
    .poll(() => page.evaluate(() => (window as any).instruments))
    .toEqual({
      line: "ping\r\n",
      closed: true,
      events: [
        [144, 60, 96],
        [128, 60, 0],
      ],
    });
});
test("both native models, illuminated packages and attribution", async ({
  page,
}, info) => {
  test.setTimeout(60000);
  page.on("console", (m) => {
    if (["error", "warning"].includes(m.type()))
      console.log(m.text().slice(0, 160));
  });
  await page.goto("./");
  for (const [name, count] of [
    ["Reimu", 12],
    ["Cirno", 6],
  ] as const) {
    await page.locator(".chooser ." + name).click();
    await expect(page.getByLabel("旋转模型")).toBeVisible({ timeout: 12000 });
    await expect(page.locator(".board i")).toHaveCount(count);
    await expect
      .poll(() =>
        page
          .locator(".board i")
          .evaluateAll(
            (els) =>
              els.filter((el) => Number(getComputedStyle(el).opacity) > 0.6)
                .length,
          ),
      )
      .toBe(count);
    await page.screenshot({
      path: info.outputPath(name + ".png"),
      fullPage: true,
    });
    await page.getByText("背面", { exact: true }).click();
    await expect(page.locator(".board i").first()).toBeHidden();
    await page.screenshot({
      path: info.outputPath(name + "-back.png"),
      fullPage: true,
    });
  }
  await page.locator(".chooser .Cirno").click();
  await expect(page.locator(".board")).toHaveCount(0);
  await expect(page.locator("footer a")).toHaveText([
    "PCB:Mizuhasi Yukkie",
    "DAPLink:ylj2000",
    "Fork:Sighthesia",
  ]);
});
test("generic USB stays blank; explicitly named Reimu is read-only and cleared on detach", async ({
  page,
}) => {
  await page.addInitScript(() => {
    const d = {
      productName: "CH32V20x",
      open() {
        throw Error("Unexpected open");
      },
    };
    const hid = Object.assign(new EventTarget(), {
      requestDevice: async () => [d],
    });
    Object.defineProperty(navigator, "hid", { value: hid });
    Object.assign(window, {
      d,
      detach: () =>
        hid.dispatchEvent(
          Object.assign(new Event("disconnect"), { device: d }),
        ),
    });
  });
  await page.goto("./");
  await page.getByText("连接 USB 设备").click();
  await expect(page.getByText(/无法确认板型/)).toBeVisible();
  await expect(page.locator(".board")).toHaveCount(0);
  await page.evaluate(() => {
    (window as any).d.productName = "ReimuMoePCB_DAPLink";
  });
  await page.getByText("连接 USB 设备").click();
  await expect(page.locator(".board i")).toHaveCount(12);
  await expect(page.getByText("保存到设备")).toHaveCount(0);
  await page.evaluate(() => (window as any).detach());
  await expect(page.locator(".board")).toHaveCount(0);
});

test("direct links only choose the requested simulation", async ({ page }) => {
  await page.goto("./#reimu");
  await expect(page.locator(".board i")).toHaveCount(12);
  await page.goto("./#cirno");
  await expect(page.locator(".board i")).toHaveCount(6);
  await page.goto("./#unknown");
  await expect(page.locator(".board")).toHaveCount(0);
});
