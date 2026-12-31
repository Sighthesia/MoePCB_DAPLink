import { valid } from "./device";
import type { Variant } from "./Preview";

export const CONFIG_SCHEMA = "moepcb-config/v1";

export type UsbPersonalityName = "dap_v2" | "midi";

export interface BoardConfigJson {
  schema: typeof CONFIG_SCHEMA;
  board: "cirno" | "reimu";
  pattern: number;
  brightness: number;
  rememberEnabled: boolean;
  bleAdvertising: boolean;
  touchLocked: boolean;
  usbPersonality: UsbPersonalityName;
  preset?: string;
  exportedAt?: string;
}

export interface ConfigPreset {
  id: string;
  name: string;
  description: string;
  prefs: [number, number, number, number, number, number];
}

// Tuple order matches Panel_Key_Web (firmware/dap/panel_key.c):
// [pattern, brightness, remember_enabled, ble_advertising, touch_locked, usb_personality]
export const DEFAULT_PREFS: [number, number, number, number, number, number] = [
  0, 1, 1, 1, 0, 0,
];

export const OFFICIAL_PRESETS: ConfigPreset[] = [
  {
    id: "factory",
    name: "官方默认",
    description: "冰晶流光 · 柔和 · 记忆/广播开 · 触摸解锁",
    prefs: [0, 1, 1, 1, 0, 0],
  },
  {
    id: "star-stay",
    name: "星光驻留",
    description: "星光驻留 · 柔和 · 记忆/广播开 · 触摸解锁",
    prefs: [6, 1, 1, 1, 0, 0],
  },
  {
    id: "debug-focus",
    name: "调试专注",
    description: "冰晶流光 · 微光 · 广播关 · 锁定防误触",
    prefs: [0, 0, 1, 0, 1, 0],
  },
  {
    id: "desk-show",
    name: "桌面展示",
    description: "彩虹漫游 · 明亮 · 记忆/广播开 · 触摸解锁",
    prefs: [2, 2, 1, 1, 0, 0],
  },
];

export function prefsToConfigJson(
  prefs: number[],
  variant: Variant = "Cirno",
  preset?: string,
): BoardConfigJson {
  if (!valid(prefs)) {
    throw Error("当前配置无效，无法导出");
  }
  const out: BoardConfigJson = {
    schema: CONFIG_SCHEMA,
    board: variant === "Reimu" ? "reimu" : "cirno",
    pattern: prefs[0],
    brightness: prefs[1],
    rememberEnabled: !!prefs[2],
    bleAdvertising: !!prefs[3],
    touchLocked: !!prefs[4],
    usbPersonality: prefs[5] === 1 ? "midi" : "dap_v2",
    exportedAt: new Date().toISOString(),
  };
  if (preset) out.preset = preset;
  return out;
}

export function parseConfigJson(
  raw: string,
  expectedVariant: Variant = "Cirno",
  dualCapable = true,
): { prefs: number[]; preset?: string } {
  let obj: Record<string, unknown>;
  try {
    obj = JSON.parse(raw) as Record<string, unknown>;
  } catch {
    throw Error("JSON 格式错误");
  }
  if (!obj || typeof obj !== "object" || obj.schema !== CONFIG_SCHEMA) {
    throw Error("不支持的配置文件格式（需要 moepcb-config/v1）");
  }
  const expectedBoard = expectedVariant === "Reimu" ? "reimu" : "cirno";
  if (typeof obj.board === "string" && obj.board.toLowerCase() !== expectedBoard) {
    throw Error(`配置文件板型为 ${obj.board}，与当前 ${expectedBoard} 不符`);
  }
  if (
    typeof obj.pattern !== "number" ||
    typeof obj.brightness !== "number" ||
    typeof obj.rememberEnabled !== "boolean" ||
    typeof obj.bleAdvertising !== "boolean" ||
    typeof obj.touchLocked !== "boolean"
  ) {
    throw Error("配置文件缺少必要字段或字段类型错误");
  }
  let usb = 0;
  if (obj.usbPersonality === "midi") {
    usb = dualCapable ? 1 : 0;
  } else if (obj.usbPersonality !== undefined && obj.usbPersonality !== "dap_v2") {
    throw Error("usbPersonality 仅支持 dap_v2 或 midi");
  }
  const prefs = [
    obj.pattern,
    obj.brightness,
    obj.rememberEnabled ? 1 : 0,
    obj.bleAdvertising ? 1 : 0,
    obj.touchLocked ? 1 : 0,
    usb,
  ];
  if (!valid(prefs)) {
    throw Error("配置文件中的参数超出允许范围");
  }
  return {
    prefs,
    preset: typeof obj.preset === "string" ? obj.preset : undefined,
  };
}

export function downloadConfigJson(prefs: number[], variant: Variant = "Cirno") {
  const data = prefsToConfigJson(prefs, variant);
  const blob = new Blob([JSON.stringify(data, null, 2) + "\n"], {
    type: "application/json",
  });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = `moepcb-${data.board}-config.json`;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}
