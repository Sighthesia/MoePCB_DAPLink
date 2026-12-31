import { useState, useEffect, useRef } from "react";
import { createRoot } from "react-dom/client";
import {
  Snowflake,
  Usb,
  Sun,
  SlidersHorizontal,
  Bluetooth,
  Hand,
  Power,
  Radio,
  ChevronRight,
  Check,
  RotateCcw,
  Download,
  Upload,
  Heart,
  CloudSnow,
  Waves,
  Gamepad2,
  Star,
  Sparkles,
  Rainbow,
  Moon,
  RefreshCw,
  Settings,
  Lightbulb,
  Unplug,
  MousePointer2,
  ArrowRight,
  Scan,
  Save,
} from "lucide-react";
import { Board, valid } from "./device";
import { radio } from "./ble";
import { Preview, type Variant } from "./Preview";
import { Instruments } from "./Instruments";
import { example, pack, Editor } from "./sequence";
import {
  DEFAULT_PREFS,
  OFFICIAL_PRESETS,
  downloadConfigJson,
  parseConfigJson,
  type ConfigPreset,
} from "./config";
import { fetchManifest, fetchRemotePresets } from "./remote";
import "./style.css";

const host = document.getElementById("root")!;
const blogCss = host.dataset.blogCss;
const names = [
  "冰晶流光",
  "阶梯冰晶",
  "彩虹漫游",
  "游戏脉冲",
  "涟漪",
  "星光",
  "星光驻留",
];
const icons = [Snowflake, CloudSnow, Rainbow, Gamepad2, Waves, Sparkles, Star];
const pages = ["我的设备", "灯光", "伙伴", "工具", "设置"];
const initial = [0, 1, 1, 1, 0, 0];
function linkedVariant(): Variant | undefined {
  switch (location.hash.toLowerCase()) {
    case "#cirno":
      return "Cirno";
    case "#reimu":
      return "Reimu";
  }
}

const Title = blogCss ? "h2" : "h1";

function App() {
  const [page, go] = useState(0),
    [board, setBoard] = useState<Board>(),
    [base, setBase] = useState(initial),
    [prefs, set] = useState(initial);
  const [notice, say] = useState(""),
    [busy, wait] = useState(false),
    [dark, theme] = useState(false),
    [peer, setPeer] = useState<Awaited<ReturnType<typeof radio>>>();
  const [saved, save] = useState<number[][]>(() => {
    try {
      return JSON.parse(localStorage.getItem("presets") || "[]").filter(
        (x: unknown) => Array.isArray(x) && valid(x),
      );
    } catch {
      return [];
    }
  });
  const [report, show] = useState(""),
    [pad, pads] = useState(""),
    [help, toggle] = useState(false);
  const taskActive = useRef(false);
  const session = useRef<Board | undefined>(undefined);
  const [seq, setSeq] = useState(example),
    [custom, design] = useState(false);
  const [presets, setPresets] = useState<ConfigPreset[]>(OFFICIAL_PRESETS);
  const [manual, select] = useState<Variant | undefined>(linkedVariant);
  useEffect(() => {
    function onLink() {
      if (session.current) return;
      select(linkedVariant());
      go(0);
      design(false);
      sync(initial);
      say("");
    }
    window.addEventListener("hashchange", onLink);
    return () => window.removeEventListener("hashchange", onLink);
  }, []);
  const variant = board?.variant ?? manual;
  const cirno = variant === "Cirno";
  const editing = cirno && custom && page === 1;
  const dirty = String(base) !== String(prefs);
  const [p, b] = prefs;
  const Icon = icons[p];
  function edit(i: number, x: number) {
    if (!busy) {
      set((prev) => prev.map((n, j) => (i === j ? x : n)));
      say("");
    }
  }
  function sync(a: number[]) {
    setBase(a);
    set(a);
  }
  function clear() {
    select(undefined);
    session.current = undefined;
    setBoard(undefined);
    sync(initial);
    show("");
    pads("");
    setPeer(undefined);
  }
  useEffect(() => {
    function leave() {
      const s = session.current;
      clear();
      void s?.close();
    }
    function removed(e: HIDConnectionEvent) {
      if (e.device === session.current?.device) {
        leave();
        say("USB 已拔出，已返回模拟模式");
      }
    }
    navigator.hid?.addEventListener("disconnect", removed);
    window.addEventListener("pagehide", leave);
    return () => {
      window.removeEventListener("pagehide", leave);
      navigator.hid?.removeEventListener("disconnect", removed);
    };
  }, []);
  async function run(task: () => Promise<void>) {
    if (taskActive.current) {
      say("设备正在同步，请稍后再试");
      return;
    }
    taskActive.current = true;
    wait(true);
    say("");
    try {
      await task();
    } catch (e) {
      if (board && cirno && !board.device.opened) clear();
      say(e instanceof Error ? e.message : String(e));
    } finally {
      taskActive.current = false;
      wait(false);
    }
  }
  // A physical touch or panel operation can change preferences while the
  // editor is open. Never replace a dirty draft; the board also compares it.
  useEffect(() => {
    if (!board || !cirno || dirty || busy || board.preview) return;
    let disposed = false;
    async function refresh() {
      if (document.hidden || taskActive.current || disposed) return;
      taskActive.current = true;
      try {
        const actual = await board!.read();
        if (
          !disposed &&
          session.current === board &&
          String(actual) !== String(base)
        ) {
          sync(actual);
          say("已同步板上设置");
        }
      } catch (e) {
        if (!disposed) {
          await board!.close();
          clear();
          say(String(e));
        }
      } finally {
        taskActive.current = false;
      }
    }
    const timer = setInterval(refresh, 2000);
    return () => {
      disposed = true;
      clearInterval(timer);
    };
  }, [board, dirty, busy, base]);
  function connect() {
    void run(async () => {
      if (board) {
        if (board.preview) await board.restore().catch(() => say("恢复未确认"));
        await board.close();
        clear();
        say(board.preview ? "已断开，恢复预览未确认" : "已释放 USB 接口");
        return;
      }
      const result = await Board.connect();
      session.current = result.board;
      select(undefined);
      go(0);
      design(false);
      setBoard(result.board);
      sync(result.prefs ?? initial);
      show("");
      setPeer(undefined);
      say(
        result.prefs ? "已读取设备设置" : "已识别灵梦，仅预览，未占用调试接口",
      );
    });
  }
  function preset() {
    const list = [
      prefs,
      ...saved.filter((a) => a[0] !== p || a[1] !== b),
    ].slice(0, 12);
    try {
      localStorage.setItem("presets", JSON.stringify(list));
      save(list);
      say("灯效与亮度已收藏到此浏览器");
    } catch {
      say("浏览器存储不可用");
    }
  }
  function exportFile() {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(
      new Blob(
        [
          JSON.stringify(
            custom
              ? { format: "moepcb-sequence/1", ...seq }
              : { format: "moepcb-light/1", pattern: p, brightness: b },
          ),
        ],
        { type: "application/json" },
      ),
    );
    a.download = "MoePCB-" + p + "-" + b + ".json";
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  }
  function applyLight(x: number, y: number) {
    set([x, y, ...prefs.slice(2)]);
    say("已载入预览");
  }
  function line(
    i: number,
    label: string,
    icon: React.ReactNode,
    invert = false,
  ) {
    const on = !!prefs[i] !== invert;
    return (
      <button
        className="line"
        key={i}
        role="switch"
        aria-checked={on}
        onClick={() => edit(i, 1 - prefs[i])}
      >
        {icon}
        {label}
        <span className="switch" />
      </button>
    );
  }
  const levels = (
    <div className="level">
      <Sun />
      亮度
      <div className="steps">
        {["微光", "柔和", "明亮", "高亮"].map((x, i) => (
          <button key={x} aria-pressed={b === i} onClick={() => edit(1, i)}>
            {x}
          </button>
        ))}
      </div>
    </div>
  );
  function lights() {
    return (
      <>
        <div className="group">
          <button aria-pressed={!custom} onClick={() => design(false)}>
            内置灯效
          </button>
          <button aria-pressed={custom} onClick={() => design(true)}>
            自定义动画
          </button>
        </div>
        {custom ? (
          <Editor
            value={seq}
            set={setSeq}
            send={
              board && board.capabilities & 4
                ? (value) =>
                    run(async () => {
                      await board.sequence(pack(value));
                      say(value.frames.length ? "设备已开始播放" : "已停止");
                    })
                : undefined
            }
          />
        ) : (
          <>
            <div className="patterns">
              {names.map((n, i) => {
                const I = icons[i];
                return (
                  <button
                    key={i}
                    aria-pressed={i === p}
                    onClick={() => edit(0, i)}
                  >
                    <I />
                    {n}
                    {p === i && <Check />}
                  </button>
                );
              })}
            </div>
            {levels}
          </>
        )}
        <div className="group">
          {!custom && (
            <button onClick={preset}>
              <Heart />
              收藏
            </button>
          )}
          <button onClick={exportFile}>
            <Download />
            导出
          </button>
          <label className="file">
            <Upload />
            导入
            <input
              type="file"
              accept=".json"
              onChange={(e) => {
                const f = e.target.files?.[0];
                e.target.value = "";
                if (f)
                  void run(async () => {
                    if (f.size > 1024) throw Error("预设过大");
                    const x = JSON.parse(await f.text());
                    if (x.format === "moepcb-sequence/1" && x.frames?.length) {
                      pack(x);
                      setSeq({ duration: x.duration, frames: x.frames });
                      design(true);
                      return;
                    }
                    if (
                      x.format !== "moepcb-light/1" ||
                      !valid([x.pattern, x.brightness, 1, 1, 0, 0])
                    )
                      throw Error("预设无效");
                    design(false);
                    applyLight(x.pattern, x.brightness);
                  });
              }}
            />
          </label>
        </div>
        {!custom && !!saved.length && (
          <>
            <h3>我的收藏</h3>
            <div className="group">
              {saved.map((a) => (
                <button key={a.join()} onClick={() => applyLight(a[0], a[1])}>
                  {names[a[0]]} · {a[1] + 1} 档
                </button>
              ))}
            </div>
          </>
        )}
      </>
    );
  }
  const radioReady = peer && peer.id !== board?.id;
  const changed = p !== base[0] || b !== base[1];
  return (
    <div className={dark ? "app dark" : "app"}>
      <header>
        <div className="bar">
          {!blogCss && (
            <button className="brand" onClick={() => go(0)}>
              <img src="./ice.svg" alt="" />
              MoePCB
            </button>
          )}
          <nav>
            {pages.map((x, i) => (
              <button
                key={i}
                aria-current={i === page ? "page" : undefined}
                onClick={() => {
                  go(i);
                  say("");
                }}
              >
                {x}
              </button>
            ))}
          </nav>
          {!blogCss && (
            <button
              className="theme"
              title="切换主题"
              aria-label="切换主题"
              onClick={() => theme(!dark)}
            >
              {dark ? <Sun /> : <Moon />}
            </button>
          )}
          {(!blogCss || variant || board) && (
            <button className="primary" disabled={busy} onClick={connect}>
              {board ? <Unplug /> : <Usb />}
              {board ? (cirno ? "断开设备" : "结束预览") : "连接设备"}
            </button>
          )}
        </div>
      </header>
      <main>
        {variant ? (
          <Preview
            variant={variant}
            key={variant}
            sequence={editing ? seq : undefined}
            prefs={prefs}
            edit={edit}
          />
        ) : (
          <section className="stage welcome">
            <div className="orbit" />
            <div className="orbit second" />
            <div className="mark">
              <Usb size={54} />
            </div>
            <h2>连接你的 MoePCB</h2>
            <p>连接设备自动识别，或选择一块板卡体验灯效。</p>
            <button className="primary" disabled={busy} onClick={connect}>
              <Usb />
              连接 USB 设备
            </button>
          </section>
        )}
        <article>
          <div className="status">
            <span className={board ? "connected" : ""}>
              {board ? (cirno ? "USB 已连接" : "已识别 · 仅预览") : "模拟体验"}
            </span>
            {board ? board.id || board.device.productName : "未连接设备"}
          </div>
          <div className="heading">
            <Title className="title">
              {
                [
                  cirno ? "琪露诺" : variant ? "博丽灵梦" : "选择板卡",
                  "灯光设计",
                  "伙伴互动",
                  "开发工具",
                  "设备设置",
                ][page]
              }
            </Title>
            {!page && variant && <em>{variant}</em>}
            {cirno && board && (
              <button
                title="重新读取，放弃页面改动"
                aria-label="重新读取"
                disabled={busy}
                onClick={() =>
                  run(async () => {
                    sync(await board.read());
                    say("已重新读取");
                  })
                }
              >
                <RefreshCw />
              </button>
            )}
          </div>
          {page === 0 && (
            <div className="sub">
              MoePCB DAPLink <span>/</span> CH32V208
            </div>
          )}
          <fieldset disabled={busy}>
            {!board && page !== 3 && (
              <div className="chooser">
                {(["Cirno", "Reimu"] as const).map((v) => (
                  <button
                    key={v}
                    className={v}
                    aria-pressed={variant === v}
                    onClick={() => {
                      if (location.hash)
                        history.replaceState(
                          null,
                          "",
                          location.pathname + location.search,
                        );
                      select(variant === v ? undefined : v);
                      design(false);
                      sync(initial);
                      say("");
                    }}
                  >
                    {v === "Cirno" ? <Snowflake /> : <Sparkles />}
                    <span>
                      {v === "Cirno" ? "琪露诺" : "博丽灵梦"}
                      <small>
                        {v} · {v === "Cirno" ? 6 : 12} LED
                      </small>
                    </span>
                    {variant === v ? <Check /> : <ChevronRight />}
                  </button>
                ))}
              </div>
            )}
            {!variant && page !== 3 && (
              <div className="tips">
                <h3>
                  <Scan />
                  首次使用
                </h3>
                <p>
                  使用桌面版 Chrome 或 Edge 连接 USB，选择对应的 CMSIS-DAP
                  设备。开始调试前请先断开。
                </p>
                <p>通用 USB 名称不代表具体板型。手动选择只开启本地预览。</p>
              </div>
            )}
            {variant === "Reimu" && page !== 3 && (
              <div className="tips">
                <h3>双灯链 · 彩虹涟漪</h3>
                <p>左链 5 颗，右链 7 颗。预览运行灵梦固件的原始灯效。</p>
                <p>
                  旧版灵梦固件未提供网页设置接口，仅支持预览。串口与 MIDI
                  可在工具页独立使用。
                </p>
              </div>
            )}
            {cirno && page === 0 && (
              <>
                <button className="feature" onClick={() => go(1)}>
                  <span className={"tile t" + p}>
                    <Icon />
                  </span>
                  <div>
                    <small>灯光效果</small>
                    <strong>{names[p]}</strong>
                  </div>
                  <ChevronRight />
                </button>
                {levels}
                <div className="rows">
                  {line(4, "触摸响应", <Hand />, true)}
                  {line(3, "蓝牙广播", <Bluetooth />)}
                  {line(2, "断电记忆", <Power />)}
                </div>
              </>
            )}
            {cirno && page === 1 && lights()}
            {cirno && page === 2 && (
              <>
                <h3>
                  <Radio />
                  附近同步
                </h3>
                <p>
                  两块发现版板卡使用相同灯效时会自动同步。摸头试试对方的回应，或同时按住头部蓄力。
                </p>
                {board && !!(board.capabilities & 2) && (
                  <button
                    onClick={() => run(async () => show(await board.nearby()))}
                  >
                    读取附近伙伴
                  </button>
                )}{" "}
                {report && <p>{report}</p>}
                <h3>
                  <Bluetooth />
                  蓝牙短连接
                </h3>
                <p>
                  连接期间会暂停板间发现，操作后自动断开。仅临时控灯，不改变固定伙伴。
                </p>
                <button
                  onClick={() =>
                    run(async () => {
                      setPeer(undefined);
                      setPeer(await radio());
                    })
                  }
                >
                  <Scan />
                  选择蓝牙设备
                </button>
                {peer && (
                  <>
                    <p>
                      {peer.id}{" "}
                      {radioReady
                        ? "· 请关闭板上菜单并按住实体键"
                        : "· 与 USB 为同一块板"}
                    </p>
                    {radioReady && (
                      <div className="group">
                        {["闪灯定位", "发送当前灯效"].map((x, i) => (
                          <button
                            key={x}
                            onClick={() =>
                              run(async () => {
                                await radio(
                                  peer.device,
                                  peer.id,
                                  i ? p : 255,
                                  i ? b : 255,
                                );
                                say("蓝牙设备已确认");
                              })
                            }
                          >
                            {x}
                          </button>
                        ))}
                      </div>
                    )}
                  </>
                )}
              </>
            )}
            {page === 3 && (
              <>
                <h3>
                  <SlidersHorizontal />
                  触摸诊断
                </h3>
                {cirno && board ? (
                  <>
                    <button
                      onClick={() => run(async () => pads(await board.pads()))}
                    >
                      采样一次
                    </button>
                    <p>{pad}</p>
                  </>
                ) : (
                  <p>通过 USB 连接后可读取三路触摸变化量。</p>
                )}
                <Instruments />
              </>
            )}
            {cirno && page === 4 && (
              <>
                <h3>
                  <Settings />
                  启动偏好
                </h3>
                {line(2, "断电记忆", <Power />)}
                {line(4, "触摸响应", <Hand />, true)}
                {line(3, "蓝牙广播", <Bluetooth />)}
                {board && !!(board.capabilities & 1) && (
                  <>
                    <label>
                      下次启动{" "}
                      <select
                        disabled={!prefs[2]}
                        value={prefs[5]}
                        onChange={(e) => edit(5, +e.target.value)}
                      >
                        <option value="0">DAP v2</option>
                        <option value="1">USB-MIDI</option>
                      </select>
                    </label>
                    <p>MIDI 模式下没有 DAP v2 接口。</p>
                  </>
                )}
                <h3>配置备份与官方预设</h3>
                <div className="group">
                  {presets.map((item) => (
                    <button
                      key={item.id}
                      title={item.description}
                      onClick={() => {
                        const next = [...item.prefs];
                        if (!board || !(board.capabilities & 1)) next[5] = prefs[5];
                        set(next);
                        say(`已载入「${item.name}」预设，点「保存到设备」生效`);
                      }}
                    >
                      {item.name}
                    </button>
                  ))}
                  <button
                    onClick={() =>
                      void run(async () => {
                        const m = await fetchManifest();
                        const dual = !!(board && board.capabilities & 1);
                        const remote = await fetchRemotePresets(
                          m,
                          variant ?? "Cirno",
                          dual,
                        );
                        if (!remote.length) {
                          throw Error("清单中暂无当前板型的官方预设");
                        }
                        setPresets(remote);
                        say(`已从 GitHub 同步 ${remote.length} 个官方预设`);
                      })
                    }
                  >
                    <RefreshCw />
                    同步官方预设
                  </button>
                </div>
                <div className="group">
                  <button
                    onClick={() => {
                      const next = [...DEFAULT_PREFS];
                      if (!board || !(board.capabilities & 1)) next[5] = prefs[5];
                      set(next);
                      say("已恢复默认配置到草稿，点「保存到设备」生效");
                    }}
                  >
                    <RotateCcw />
                    恢复默认
                  </button>
                  <button
                    onClick={() => {
                      try {
                        downloadConfigJson(prefs, variant ?? "Cirno");
                        say("已导出 JSON 配置备份");
                      } catch (e) {
                        say(e instanceof Error ? e.message : String(e));
                      }
                    }}
                  >
                    <Download />
                    导出 JSON
                  </button>
                  <label className="file">
                    <Upload />
                    导入 JSON
                    <input
                      type="file"
                      accept=".json"
                      onChange={(e) => {
                        const f = e.target.files?.[0];
                        e.target.value = "";
                        if (!f) return;
                        void run(async () => {
                          if (f.size > 4096) throw Error("配置文件过大");
                          const dual = !!(board && board.capabilities & 1);
                          const parsed = parseConfigJson(
                            await f.text(),
                            variant ?? "Cirno",
                            dual,
                          );
                          if (!dual) parsed.prefs[5] = prefs[5];
                          set(parsed.prefs);
                          say(
                            `已导入${parsed.preset ? `「${parsed.preset}」` : ""}配置，点「保存到设备」生效`,
                          );
                        });
                      }}
                    />
                  </label>
                </div>
                <h3>设备信息</h3>
                <p>
                  {board
                    ? board.id +
                      " · " +
                      board.version +
                      " · " +
                      (board.mode ? "MIDI" : "DAP v2")
                    : "连接后读取固件和 USB 模式"}
                </p>
                <a
                  href="https://github.com/Sighthesia/ReimuMoePCB_DAPLink"
                  target="_blank"
                  rel="noreferrer"
                >
                  项目源码与文档 ↗
                </a>
              </>
            )}
            {cirno && !editing && [0, 1, 4].includes(page) && (
              <>
                {!prefs[2] && (
                  <p>断电记忆关闭：其他偏好只在本次通电期间生效。</p>
                )}
                {board ? (
                  <>
                    <div className="group actions">
                      <button
                        onClick={() =>
                          run(async () => {
                            await board.light();
                            say("背光定位已启动");
                          })
                        }
                      >
                        <Lightbulb />
                        定位
                      </button>
                      {(changed || board.preview) && (
                        <button
                          onClick={() =>
                            run(async () => {
                              if (board.preview) {
                                sync(await board.restore());
                                say("已恢复板上设置");
                              } else {
                                await board.light(
                                  p === base[0] ? 255 : p,
                                  b === base[1] ? 255 : b,
                                );
                                say("正在板上临时预览");
                              }
                            })
                          }
                        >
                          {board.preview ? "恢复设置" : "实机预览"}
                        </button>
                      )}
                      <button
                        className="primary"
                        disabled={!dirty}
                        onClick={() =>
                          run(async () => {
                            sync(await board.save(base, prefs));
                            say("已保存并回读确认");
                          })
                        }
                      >
                        <Save />
                        保存到设备
                      </button>
                    </div>
                    {dirty && (
                      <button className="link" onClick={() => set(base)}>
                        <RotateCcw />
                        撤销网页改动
                      </button>
                    )}
                  </>
                ) : (
                  <div className="actions">
                    <button className="primary wide" onClick={connect}>
                      <Usb />
                      连接 USB 设备
                      <ArrowRight />
                    </button>
                    <button className="link" onClick={() => toggle(!help)}>
                      如何连接？
                    </button>
                    {help && (
                      <p>
                        使用桌面 Chrome 或
                        Edge，插入支持网页配置的板卡，退出其他调试工具，点击连接并选择
                        对应的 CMSIS-DAP。Linux 需具备 hidraw 读写权限。
                      </p>
                    )}
                  </div>
                )}
              </>
            )}
          </fieldset>
          {busy && <p role="status">正在与设备通信…</p>}
          {notice && (
            <p className="notice" role="status">
              {notice}
            </p>
          )}
        </article>
      </main>
      <footer>
        <span>
          <MousePointer2 />{" "}
          {board && cirno
            ? "保存后可断开，调试前请释放 USB"
            : "模拟操作不会写入设备"}
        </span>
        <span>
          <a
            href="https://github.com/MizuhasiYukkie/MOE-PCB"
            target="_blank"
            rel="noreferrer"
          >
            PCB:Mizuhasi Yukkie
          </a>
          <a
            href="https://oshwhub.com/ylj2000/dap_v208_v305_open?code=AC-3f19f029eac24a3aa51cdf3ef71813f0"
            target="_blank"
            rel="noreferrer"
          >
            DAPLink:ylj2000
          </a>
          <a
            href="https://github.com/Sighthesia/ReimuMoePCB_DAPLink"
            target="_blank"
            rel="noreferrer"
          >
            Fork:Sighthesia
          </a>
        </span>
      </footer>
    </div>
  );
}
let mount = host;
if (blogCss) {
  const matchTheme = () =>
    host.toggleAttribute(
      "data-dark",
      document.documentElement.classList.contains("dark"),
    );
  matchTheme();
  new MutationObserver(matchTheme).observe(document.documentElement, {
    attributeFilter: ["class"],
  });
  const shadow = host.attachShadow({ mode: "open" });
  const css = document.createElement("link");
  css.rel = "stylesheet";
  css.href = blogCss;
  mount = document.createElement("div");
  mount.hidden = true;
  css.onload = css.onerror = () => {
    mount.hidden = false;
  };
  shadow.append(css, mount);
  const manifest = document.querySelector<HTMLLinkElement>(
    'link[rel="manifest"]',
  );
  if (manifest) manifest.href = "./app.webmanifest";
}
createRoot(mount).render(<App />);
if (import.meta.env.PROD && "serviceWorker" in navigator) {
  navigator.serviceWorker.register("./sw.js");
  if (blogCss && navigator.onLine) {
    const assets = Array.from(
      document.querySelectorAll<
        HTMLLinkElement | HTMLScriptElement | HTMLImageElement
      >('link[rel="stylesheet"],script[src],img[src]'),
      (el) => (el instanceof HTMLLinkElement ? el.href : el.src),
    ).filter(
      (url) =>
        new URL(url).origin === location.origin &&
        !url.startsWith(new URL("./", location.href).href),
    );
    navigator.serviceWorker.ready.then(({ active }) =>
      active?.postMessage({ type: "blog-shell", assets: [...new Set(assets)] }),
    );
  }
}
