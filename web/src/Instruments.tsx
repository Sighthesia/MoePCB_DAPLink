import { useEffect, useRef, useState } from "react";
import { Bluetooth, Download, Music, RefreshCw, Terminal, Upload } from "lucide-react";
import { hex } from "./device";
import { otaFlashOverBle, otaFlashOverUsb } from "./ota";
import {
  RELEASES_URL,
  fetchManifest,
  fetchVerifiedFirmware,
  type ReleaseManifest,
  type RemoteFirmwareEntry,
} from "./remote";
export function Instruments() {
  const [baud, setBaud] = useState(115200),
    [port, setPort] = useState<SerialPort>(),
    [log, setLog] = useState(""),
    [msg, setMsg] = useState(""),
    [err, error] = useState("");
  const [pending, setPending] = useState(false),
    [outputs, setOutputs] = useState<MIDIOutput[]>([]),
    [out, setOut] = useState(0);
  const [otaFile, setOtaFile] = useState<Uint8Array | null>(null),
    [otaName, setOtaName] = useState(""),
    [otaStatus, setOtaStatus] = useState(""),
    [otaBusy, setOtaBusy] = useState(false);
  const [manifest, setManifest] = useState<ReleaseManifest | null>(null),
    [remoteBusy, setRemoteBusy] = useState(false);
  const reader = useRef<ReadableStreamDefaultReader<Uint8Array> | null>(null);
  const binary = useRef(false),
    alive = useRef(true);
  useEffect(() => {
    const close = () => {
      alive.current = false;
      void reader.current?.cancel().catch(() => {});
    };
    window.addEventListener("pagehide", close);
    return () => {
      close();
      window.removeEventListener("pagehide", close);
    };
  }, []);
  async function connect() {
    setPending(true);
    error("");
    let d: SerialPort | undefined;
    try {
      if (!navigator.serial) throw Error("当前浏览器不支持 Web Serial");
      d = await navigator.serial.requestPort();
      if (!alive.current) return;
      await d.open({ baudRate: baud });
      if (!alive.current) return;
      setPort(d);
      const r = d.readable!.getReader();
      reader.current = r;
      const decoder = new TextDecoder();
      while (alive.current) {
        const { value, done } = await r.read();
        if (done) break;
        const text = binary.current
          ? hex(value).replace(/../g, "$& ")
          : decoder.decode(value, { stream: true });
        setLog((old) => (old + text).slice(-8000));
      }
    } catch (e) {
      error(String(e));
    } finally {
      reader.current?.releaseLock();
      reader.current = null;
      await d?.close().catch(() => {});
      setPort(undefined);
      setPending(false);
    }
  }
  async function send() {
    try {
      if (!port?.writable) return;
      const w = port.writable.getWriter();
      try {
        await w.write(new TextEncoder().encode(msg + "\r\n"));
        setMsg("");
      } finally {
        w.releaseLock();
      }
    } catch (e) {
      error(String(e));
    }
  }
  async function midi() {
    try {
      if (!navigator.requestMIDIAccess)
        throw Error("当前浏览器不支持 Web MIDI");
      const ports = Array.from(
        (await navigator.requestMIDIAccess()).outputs.values(),
      );
      setOutputs(ports);
      setOut(0);
      error(ports.length ? "" : "未发现 MIDI 输出，请确认 USB 模式");
    } catch (e) {
      error(String(e));
    }
  }
  async function loadManifest() {
    error("");
    setRemoteBusy(true);
    setOtaStatus("正在从 GitHub 获取固件清单…");
    try {
      const m = await fetchManifest();
      setManifest(m);
      setOtaStatus(
        `已获取清单（${m.firmware.length} 个固件，${m.presets.length} 个预设）`,
      );
    } catch (e) {
      error(String(e));
      setOtaStatus("");
    } finally {
      setRemoteBusy(false);
    }
  }
  async function loadRemoteFirmware(entry: RemoteFirmwareEntry) {
    error("");
    setRemoteBusy(true);
    setOtaStatus(`正在下载并校验 ${entry.filename}…`);
    try {
      const data = await fetchVerifiedFirmware(entry);
      setOtaFile(data);
      setOtaName(
        `${entry.filename} (${data.length} B · ${entry.version} · 已校验)`,
      );
      setOtaStatus("校验通过（Size / CRC-32 / SHA-256），可点击 USB 或蓝牙更新");
    } catch (e) {
      error(String(e));
      setOtaStatus("");
    } finally {
      setRemoteBusy(false);
    }
  }
  async function runOta(via: "usb" | "ble") {
    if (!otaFile) {
      error("请先选择 *_app_vcp.bin 固件文件");
      return;
    }
    error("");
    setOtaBusy(true);
    setOtaStatus(via === "usb" ? "等待选择 USB 设备…" : "等待选择蓝牙设备…");
    try {
      const fn = via === "usb" ? otaFlashOverUsb : otaFlashOverBle;
      const info = await fn(otaFile, (done, total, stage) => {
        const pct = total ? Math.round((done * 100) / total) : 0;
        setOtaStatus(`${stage} ${pct}% (${done}/${total} B)`);
      });
      setOtaStatus(`更新已提交至 ${info.boardName}，设备正在重启切换新固件。`);
    } catch (e) {
      error(String(e));
      setOtaStatus("");
    } finally {
      setOtaBusy(false);
    }
  }
  return (
    <>
      <h3>
        <Terminal />
        串口终端
      </h3>
      <div className="group">
        <select
          aria-label="波特率"
          value={baud}
          disabled={pending}
          onChange={(e) => setBaud(+e.target.value)}
        >
          {[9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600].map(
            (x) => (
              <option key={x}>{x}</option>
            ),
          )}
        </select>
        <button
          disabled={pending && !port}
          onClick={() => (port ? reader.current?.cancel() : connect())}
        >
          {port ? "关闭串口" : "打开串口"}
        </button>
        <label>
          <input
            type="checkbox"
            onChange={(e) => (binary.current = e.target.checked)}
          />
          HEX
        </label>
        <button onClick={() => setLog("")}>清空</button>
      </div>
      <pre
        ref={(el) => {
          if (el) el.scrollTop = el.scrollHeight;
        }}
      >
        {log || "等待数据…"}
      </pre>
      <form
        className="group"
        onSubmit={(e) => {
          e.preventDefault();
          void send();
        }}
      >
        <input
          aria-label="发送内容"
          value={msg}
          onChange={(e) => setMsg(e.target.value)}
          placeholder="文本 + CRLF"
        />
        <button disabled={!port}>发送</button>
      </form>
      <h3>
        <Music />
        MIDI 试奏
      </h3>
      <button onClick={midi}>选择输出端口</button>
      {!!outputs.length && (
        <>
          <select
            aria-label="MIDI 端口"
            onChange={(e) => setOut(+e.target.value)}
          >
            {outputs.map((x, i) => (
              <option value={i} key={x.id}>
                {x.name}
              </option>
            ))}
          </select>
          <div className="group">
            {[60, 62, 64, 65, 67, 69, 71].map((n, i) => (
              <button
                key={n}
                onClick={() => {
                  try {
                    outputs[out].send([144, n, 96]);
                    outputs[out].send([128, n, 0], performance.now() + 180);
                  } catch (e) {
                    error(String(e));
                  }
                }}
              >
                {"CDEFGAB"[i]}
              </button>
            ))}
          </div>
        </>
      )}
      <h3>
        <Upload />
        固件更新（OTA / Bootloader）
      </h3>
      <div className="group">
        <button
          disabled={otaBusy || remoteBusy}
          onClick={() => void loadManifest()}
        >
          <RefreshCw />
          从 GitHub 获取固件
        </button>
        <a
          href={manifest?.releasePage || RELEASES_URL}
          target="_blank"
          rel="noreferrer"
        >
          GitHub Releases ↗
        </a>
      </div>
      {manifest && (
        <div className="group">
          {manifest.firmware
            .filter((f) => f.kind === "app_ota")
            .map((f) => (
              <button
                key={f.id}
                disabled={otaBusy || remoteBusy}
                onClick={() => void loadRemoteFirmware(f)}
              >
                <Download />
                {f.label} ({f.version})
              </button>
            ))}
        </div>
      )}
      {manifest &&
        manifest.firmware.some((f) => f.kind === "factory_isp") && (
          <p>
            首次 ISP 烧录包：
            {manifest.firmware
              .filter((f) => f.kind === "factory_isp")
              .map((f, i) => (
                <span key={f.id}>
                  {i > 0 ? " / " : " "}
                  <a href={f.url} target="_blank" rel="noreferrer">
                    {f.filename}
                  </a>
                </span>
              ))}
          </p>
        )}
      <div className="group">
        <input
          type="file"
          accept=".bin"
          disabled={otaBusy || remoteBusy}
          onChange={async (e) => {
            const f = e.target.files?.[0];
            if (!f) return;
            setOtaFile(new Uint8Array(await f.arrayBuffer()));
            setOtaName(`${f.name} (${f.size} B)`);
            setOtaStatus("");
            error("");
          }}
        />
      </div>
      {otaName && <p>{otaName}</p>}
      <div className="group">
        <button disabled={otaBusy || !otaFile} onClick={() => void runOta("usb")}>
          <Upload />
          USB 更新
        </button>
        <button disabled={otaBusy || !otaFile} onClick={() => void runOta("ble")}>
          <Bluetooth />
          蓝牙更新
        </button>
      </div>
      {otaStatus && <p>{otaStatus}</p>}
      {err && <p role="alert">{err}</p>}
    </>
  );
}
