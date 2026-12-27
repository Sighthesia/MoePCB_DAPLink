import { useEffect, useRef, useState } from "react";
import { Pause, Play, Hand, Snowflake, Sparkle } from "lucide-react";
import { pack, type Sequence } from "./sequence";
const wasm = fetch("./effects.wasm")
  .then((r) => r.arrayBuffer())
  .then((b) => WebAssembly.compile(b));
const slots = [
  [75, 36],
  [77, 43.5],
  [75, 51],
  [25, 51],
  [23, 43.5],
  [25, 36],
];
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
  prefs,
  edit,
  sequence,
}: {
  sequence?: Sequence;
  prefs: number[];
  edit: (i: number, x: number) => void;
}) {
  const [pause, setPause] = useState(
    matchMedia("(prefers-reduced-motion: reduce)").matches,
  );
  const [angry, setAngry] = useState(false),
    [fault, setFault] = useState(false);
  const ref = useRef<HTMLDivElement>(null);
  const [engine, setEngine] = useState<Effects>();
  const [p, b] = prefs;
  useEffect(() => {
    wasm
      .then((mod) => {
        const e = new WebAssembly.Instance(mod).exports as Effects;
        e.LED_Animation_Init();
        setEngine(e);
      })
      .catch(() => setFault(true));
  }, []);
  useEffect(() => {
    if (!engine) return;
    engine.LED_Animation_SetPattern(p);
    engine.LED_Animation_SetBrightness(b);
    engine.LED_Animation_SetAngry(+angry);
    function start() {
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
        const rgb = new Uint8Array(engine!.memory.buffer, pos, 18);
        lights.forEach((el, i) => {
          const c = rgb.slice(i * 3, i * 3 + 3),
            m = Math.max(...c);
          el.style.backgroundColor =
            "rgb(" +
            Array.from(c, (x) => Math.round((255 * x) / (m || 1))).join(",") +
            ")";
          el.style.opacity = String((m / 255) ** 0.32);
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
    <section className="stage">
      <div className="stageTop">
        <span>
          <Snowflake size={16} /> CIRNO / 09
        </span>
        <button
          title={pause ? "播放" : "暂停"}
          aria-label={pause ? "播放" : "暂停"}
          onClick={() => setPause(!pause)}
        >
          {pause ? <Play /> : <Pause />}
        </button>
      </div>
      <div className="letters">CIRNO</div>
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
        <img draggable="false" src="./cirno.png" alt="琪露诺 PCB 正面" />
        {slots.map(([x, y], i) => (
          <i key={i} style={{ left: x + "%", top: y + "%" }} />
        ))}
        {["摸头切亮度", "愤怒反馈", "裙摆切灯效"].map((s, i) => (
          <button
            key={s}
            disabled={!!prefs[4] || !!sequence}
            title={s}
            aria-label={s}
            style={{ top: [6, 35, 52][i] + "%", height: [29, 17, 20][i] + "%" }}
            onClick={() => tap(i)}
          />
        ))}
      </div>
      <span className="hint">
        <Hand size={16} />
        {fault
          ? "预览加载失败，请刷新"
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
