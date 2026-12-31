import { parseConfigJson, type ConfigPreset } from "./config";
import type { Variant } from "./Preview";

export const REPO_URL = "https://github.com/Sighthesia/MoePCB_DAPLink";
export const RELEASES_URL = `${REPO_URL}/releases/latest`;
export const DEFAULT_MANIFEST_URL =
  "https://raw.githubusercontent.com/Sighthesia/MoePCB_DAPLink/release/manifest.json";

export const MANIFEST_SCHEMA = "moepcb-manifest/v1";

export interface RemoteFirmwareEntry {
  id: string;
  board: "cirno" | "reimu";
  kind: "app_ota" | "factory_isp";
  label: string;
  version: string;
  filename: string;
  size: number;
  crc32: string;
  sha256: string;
  url: string;
}

export interface RemotePresetEntry {
  id: string;
  board: "cirno" | "reimu";
  name: string;
  url: string;
}

export interface ReleaseManifest {
  schema: typeof MANIFEST_SCHEMA;
  repo: string;
  releasePage: string;
  updatedAt: string;
  version: string;
  firmware: RemoteFirmwareEntry[];
  presets: RemotePresetEntry[];
}

function ieeeCrc32(data: Uint8Array): number {
  let crc = 0xffffffff;
  for (let i = 0; i < data.length; i++) {
    crc ^= data[i];
    for (let j = 0; j < 8; j++) {
      crc = (crc >>> 1) ^ (crc & 1 ? 0xedb88320 : 0);
    }
  }
  return (crc ^ 0xffffffff) >>> 0;
}

async function sha256Hex(data: Uint8Array): Promise<string> {
  const buf = await crypto.subtle.digest("SHA-256", data.slice().buffer);
  return Array.from(new Uint8Array(buf), (b) =>
    b.toString(16).padStart(2, "0"),
  ).join("");
}

export async function fetchManifest(
  url = DEFAULT_MANIFEST_URL,
): Promise<ReleaseManifest> {
  const res = await fetch(url, { cache: "no-store" });
  if (!res.ok) {
    throw Error(`获取固件清单失败（HTTP ${res.status}），可改用本地文件或前往 GitHub Releases 下载`);
  }
  const obj = (await res.json()) as Partial<ReleaseManifest>;
  if (!obj || obj.schema !== MANIFEST_SCHEMA || !Array.isArray(obj.firmware)) {
    throw Error("清单格式不兼容（需要 moepcb-manifest/v1）");
  }
  return {
    schema: MANIFEST_SCHEMA,
    repo: typeof obj.repo === "string" ? obj.repo : REPO_URL,
    releasePage:
      typeof obj.releasePage === "string" ? obj.releasePage : RELEASES_URL,
    updatedAt: typeof obj.updatedAt === "string" ? obj.updatedAt : "",
    version: typeof obj.version === "string" ? obj.version : "",
    firmware: obj.firmware,
    presets: Array.isArray(obj.presets) ? obj.presets : [],
  };
}

export async function fetchVerifiedFirmware(
  entry: RemoteFirmwareEntry,
): Promise<Uint8Array> {
  const res = await fetch(entry.url, { cache: "no-store" });
  if (!res.ok) {
    throw Error(`下载固件 ${entry.filename} 失败（HTTP ${res.status}）`);
  }
  const data = new Uint8Array(await res.arrayBuffer());
  if (data.length !== entry.size) {
    throw Error(
      `固件大小校验失败：期望 ${entry.size} B，实际 ${data.length} B`,
    );
  }
  const gotCrc = `0x${ieeeCrc32(data).toString(16).toUpperCase().padStart(8, "0")}`;
  if (entry.crc32 && gotCrc !== entry.crc32.toUpperCase()) {
    throw Error(`固件 CRC-32 校验失败：期望 ${entry.crc32}，实际 ${gotCrc}`);
  }
  if (entry.sha256 && crypto.subtle) {
    const gotSha = await sha256Hex(data);
    if (gotSha.toLowerCase() !== entry.sha256.toLowerCase()) {
      throw Error("固件 SHA-256 校验失败，已阻止刷入");
    }
  }
  return data;
}

export async function fetchRemotePresets(
  manifest: ReleaseManifest,
  variant: Variant = "Cirno",
  dualCapable = true,
): Promise<ConfigPreset[]> {
  const board = variant === "Reimu" ? "reimu" : "cirno";
  const entries = manifest.presets.filter((p) => p.board === board);
  const out: ConfigPreset[] = [];
  for (const entry of entries) {
    const res = await fetch(entry.url, { cache: "no-store" });
    if (!res.ok) continue;
    const text = await res.text();
    const parsed = parseConfigJson(text, variant, dualCapable);
    out.push({
      id: entry.id,
      name: entry.name || parsed.preset || entry.id,
      description: `GitHub 官方预设 (${entry.id})`,
      prefs: parsed.prefs as ConfigPreset["prefs"],
    });
  }
  return out;
}
