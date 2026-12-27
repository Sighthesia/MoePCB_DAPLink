import { useEffect, useRef, useState } from "react";
import { Pause, Play, Hand, Snowflake, Sparkle } from "lucide-react";
import { pack, type Sequence } from "./sequence";
export type Variant = "Cirno" | "Reimu";
// OBJ millimetres in each board's 110 mm orthographic square.
// Reimu: LED22→23→24→25→3, LED21→20→16→19→18→17→15.
const centers = {
  Cirno: [
    [42.42, 63.25],
    [45.29, 56],
    [42.93, 48.51],
    [10.88, 48.26],
    [9.61, 56.13],
    [12.67, 63.25],
  ].map(([x, y]) => [x - 28, y - 50]),
  Reimu: [
    [23.33, -5.46],
    [24.73, 1.14],
    [24.35, 16.76],
    [17.74, 24.38],
    [19.39, 31.12],
    [-17.91, -27.18],
    [-16.42, -17.4],
    [-31.24, -14.48],
    [-33.02, -4.06],
    [-32.77, 5.08],
    [-25.38, 5.61],
    [-29.97, 15.24],
  ],
};
type Effects = {
  sequence: () => number;
  LED_Animation_WebSequence: (ptr: number) => number;
  memory: WebAssembly.Memory;
  step: () => number;
  LED_Animation_Init: () => void;
  LED_Animation_SetPattern: (x: number) => void;
  LED_Animation_SetBrightness: (x: number) => void;
  LED_Animation_SetAngry: (x: number) => void;
  LED_Animation_Acknowledge: () => void;
};
export function Preview({
  variant,
  prefs,
  edit,
  sequence,
}: {
  variant: Variant;
  sequence?: Sequence;
  prefs: number[];
  edit: (i: number, x: number) => void;
}) {
  const reimu = variant === "Reimu";
  const slots = centers[variant];
  const canvas = useRef<HTMLCanvasElement>(null);
  const [model, loaded] =
    useState<Awaited<ReturnType<typeof import("./model").mount>>>();
  const [yaw, rotate] = useState(0);
  const theta = (yaw * Math.PI) / 180;
  useEffect(() => {
    const el = canvas.current!;
    let gone = false,
      clean = () => {};
    if (el.getContext("webgl2", { alpha: true, antialias: true }))
      import("./model")
        .then((m) => m.mount(el, variant))
        .then((view) => {
          if (gone) view.dispose();
          else {
            loaded(view);
            clean = view.dispose;
          }
        })
        .catch(() => console.warn("使用制板图预览"));
    return () => {
      gone = true;
      clean();
    };
  }, [variant]);
  useEffect(() => {
    model?.draw(yaw);
  }, [model, yaw]);
  const [pause, setPause] = useState(
    matchMedia("(prefers-reduced-motion: reduce)").matches,
  );
  const [angry, setAngry] = useState(false),
    [fault, setFault] = useState(false);
  const ref = useRef<HTMLDivElement>(null);
  const [engine, setEngine] = useState<Effects>();
  const [p, b] = prefs;
  useEffect(() => {
    fetch(reimu ? "./reimu.wasm" : "./effects.wasm")
      .then((r) => r.arrayBuffer())
      .then((b) => WebAssembly.compile(b))
      .then((mod) => {
        const e = new WebAssembly.Instance(mod).exports as Effects;
        e.LED_Animation_Init();
        setEngine(e);
      })
      .catch(() => setFault(true));
  }, []);
  useEffect(() => {
    if (!engine) return;
    if (!reimu) {
      engine.LED_Animation_SetPattern(p);
      engine.LED_Animation_SetBrightness(b);
      engine.LED_Animation_SetAngry(+angry);
    }
    function start() {
      if (reimu) return;
      const ptr = engine!.sequence();
      new Uint8Array(engine!.memory.buffer, ptr, 50).set(
        pack(sequence ?? { frames: [], duration: 20 }),
      );
      engine!.LED_Animation_WebSequence(ptr);
    }
    start();
    let elapsed = 0;
    const lights = ref.current!.querySelectorAll<HTMLElement>("i");
    let last = performance.now() - 100,
      frame = 0;
    function tick(t: number) {
      let pos = 0;
      const n = Math.min(10, Math.floor((t - last) / 10));
      for (let i = 0; i < n; i++) {
        if (sequence && elapsed++ === 3000) {
          elapsed = 1;
          start();
        }
        pos = engine!.step();
      }
      if (n > 0) {
        last = t - last > 100 ? t : last + 10 * n;
        const rgb = new Uint8Array(
          engine!.memory.buffer,
          pos,
          slots.length * 3,
        );
        lights.forEach((el, i) => {
          const c = rgb.slice(i * 3, i * 3 + 3),
            m = Math.max(...c);
          el.style.color =
            "rgb(" +
            Array.from(c, (x) => Math.round((255 * x) / (m || 1))).join(",") +
            ")";
          el.style.opacity = String(m ? 0.68 + 0.32 * (m / 255) ** 0.32 : 0);
          el.style.setProperty(
            "--glow",
            String(0.55 + 1.65 * Math.sqrt(m / 65)),
          );
        });
      }
      if (!pause) frame = requestAnimationFrame(tick);
    }
    tick(performance.now());
    return () => cancelAnimationFrame(frame);
  }, [engine, p, b, pause, angry, sequence]);
  function tap(i: number) {
    if (prefs[4] || sequence) return;
    if (i === 1) {
      setAngry(true);
      setTimeout(() => setAngry(false), 950);
      return;
    }
    engine?.LED_Animation_Acknowledge();
    if (i === 0) edit(1, (b + 1) % 4);
    else edit(0, p === 0 ? 1 : p === 1 ? 3 : 0);
  }
  return (
    <section className={"stage " + variant}>
      <div className="stageTop">
        <span>
          {variant.toUpperCase()} · {slots.length} LED
        </span>
        <button
          title={pause ? "播放" : "暂停"}
          aria-label={pause ? "播放" : "暂停"}
          onClick={() => setPause(!pause)}
        >
          {pause ? <Play /> : <Pause />}
        </button>
      </div>
      <div className="letters">{variant.toUpperCase()}</div>
      <div className="orbit" />
      <div className="orbit second" />
      {[
        ["15%", "40%", 22],
        ["82%", "35%", 33],
        ["73%", "77%", 16],
        ["22%", "67%", 30],
        ["12%", "72%", 10],
        ["88%", "55%", 13],
      ].map(([left, top, size], i) => (
        <Sparkle
          key={i}
          style={{ position: "absolute", left, top }}
          fill="white"
          color="white"
          size={size}
        />
      ))}
      <div ref={ref} className="board">
        {!model && (
          <img
            draggable="false"
            src={"./" + variant + ".webp"}
            alt={variant + " PCB"}
          />
        )}
        <canvas ref={canvas} aria-label={variant + " 3D"} hidden={!model} />

        {slots.map(([x, y], i) => (
          <i
            key={i}
            style={{
              left:
                50 + (x * Math.cos(theta) + 0.84 * Math.sin(theta)) / 1.1 + "%",
              top: 50 - y / 1.1 + "%",
              visibility: Math.cos(theta) < 0.1 ? "hidden" : "visible",
            }}
          />
        ))}
        {!reimu &&
          yaw === 0 &&
          ["摸头切亮度", "愤怒反馈", "裙摆切灯效"].map((s, i) => (
            <button
              key={s}
              disabled={!!prefs[4] || !!sequence}
              title={s}
              aria-label={s}
              style={{
                top: [6, 35, 52][i] + "%",
                height: [29, 17, 20][i] + "%",
              }}
              onClick={() => tap(i)}
            />
          ))}
      </div>
      {model && (
        <div className="turn">
          <button onClick={() => rotate(0)}>正面</button>
          <input
            aria-label="旋转模型"
            type="range"
            min="0"
            max="180"
            value={yaw}
            onChange={(e) => rotate(+e.target.value)}
          />
          <button onClick={() => rotate(180)}>背面</button>
        </div>
      )}
      <span className="hint">
        <Hand size={16} />
        {fault
          ? "预览加载失败，请刷新"
          : reimu
            ? "双灯链 · 彩虹涟漪"
            : yaw
              ? "回到正面可模拟触摸"
              : sequence
                ? "自定义动画 · 循环预览"
                : prefs[4]
                  ? "模拟触摸已锁定"
                  : angry
                    ? "生气了！"
                    : "轻触头部、胸口或裙摆试试"}
      </span>
    </section>
  );
}
