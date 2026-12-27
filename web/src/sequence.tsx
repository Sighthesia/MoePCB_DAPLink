import { useState } from "react";
export type Sequence = { frames: string[][]; duration: number };
export const example: Sequence = {
  frames: [
    ["#42affe", "#00fbff", "#2256ff", "#bc2fff", "#ff50ad", "#54fff1"],
    ["#bc2fff", "#ff50ad", "#54fff1", "#42affe", "#00fbff", "#2256ff"],
  ],
  duration: 80,
};
export function pack(s: Sequence) {
  if (
    !Array.isArray(s.frames) ||
    s.frames.length > 4 ||
    !Number.isInteger(s.duration) ||
    s.duration < 20 ||
    s.duration > 200
  )
    throw Error("关键帧格式无效");
  const data = new Uint8Array(50);
  data[0] = s.frames.length;
  data[1] = s.duration;
  s.frames.forEach((f, i) => {
    if (!Array.isArray(f) || f.length !== 6) throw Error("每帧需要六个颜色");
    f.forEach((c, j) => {
      if (typeof c !== "string" || !/^#[a-f0-9]{6}$/i.test(c))
        throw Error("颜色格式无效");
      const n = parseInt(c.slice(1), 16);
      const v = ((n >> 8) & 0xf800) | ((n >> 5) & 2016) | ((n >> 3) & 31);
      new DataView(data.buffer).setUint16(2 + i * 12 + j * 2, v, true);
    });
  });
  return data;
}
export function Editor({
  value,
  set,
  send,
}: {
  value: Sequence;
  set: (x: Sequence) => void;
  send?: (x: Sequence) => void;
}) {
  const [index, choose] = useState(0);
  const { frames, duration } = value,
    k = Math.min(index, frames.length - 1);
  return (
    <>
      <div className="group">
        {frames.map((f, i) => (
          <button key={i} aria-pressed={i === k} onClick={() => choose(i)}>
            帧 {i + 1}
          </button>
        ))}
        <button
          disabled={frames.length === 4}
          onClick={() => {
            choose(frames.length);
            set({ ...value, frames: [...frames, frames[k].slice()] });
          }}
        >
          复制帧
        </button>
        <button
          disabled={frames.length === 1}
          onClick={() =>
            set({ ...value, frames: frames.filter((_, i) => i !== k) })
          }
        >
          删除
        </button>
      </div>
      <div className="colors">
        {frames[k].map((c, j) => (
          <label key={j}>
            <input
              type="color"
              aria-label={"灯" + (j + 1)}
              value={c}
              onChange={(e) =>
                set({
                  ...value,
                  frames: frames.map((f, i) =>
                    i !== k
                      ? f
                      : f.map((x, l) => (l === j ? e.target.value : x)),
                  ),
                })
              }
            />
            {["右上", "右中", "右下", "左下", "左中", "左上"][j]}
          </label>
        ))}
      </div>
      <label className="group">
        渐变{" "}
        <input
          type="range"
          min={20}
          max={200}
          value={duration}
          onChange={(e) => set({ ...value, duration: +e.target.value })}
        />
        {duration * 10} ms
      </label>
      {send && (
        <div className="group">
          <button className="primary" onClick={() => send(value)}>
            实机播放约 30 秒
          </button>
          <button onClick={() => send({ frames: [], duration: 20 })}>
            停止
          </button>
        </div>
      )}
      <p>按帧循环渐变。自定义动画仅供临时播放，不改变板上启动设置。</p>
    </>
  );
}
