# MoePCB Web · Cirno / Reimu

无后端的本地配置器。成品目录里运行 `./preview.sh`（Python 3），打开 http://127.0.0.1:5178/ 。无需 npm；不要双击 HTML。任意 HTTPS 静态站点也可直接托管 dist **里面的文件**，根路径或子目录均可，入口目录以 / 结尾，保留 sw.js 所在层级。首次加载等待离线缓存完成。更新后关闭此站全部标签再打开。

## 使用边界

- 默认不显示板卡。手动选择琪露诺（6 灯）或博丽灵梦（12 灯），再点同一板卡取消选择。支持 WebGL 2 时可旋转检查正反面，否则显示同一套制板数据生成的正视图。灯光仅显示在正面。预览用 Clang 编译真实 led_animation.c，时钟和 GPIO 由浏览器提供；屏幕亮度经非线性映射，不代表实测光强或板上相位。
- 灵梦采用 reimu 分支 621d468 的双灯链涟漪算法。明确标为 Reimu 的设备只显示预览，不发送 Cirno 命令；旧版 CH32V20x 不能识别型号，需要手选。包内两份固件均为琪露诺专用，勿刷入灵梦。
- USB 需要桌面 Chromium 类浏览器、支持本配置协议的 Cirno 固件和系统 HID 权限。退出正在使用探针的其他程序；选择 Cirno CMSIS-DAP。不要同时打开多个控制页。点击断开后再启动调试。网页不提供任意 DAP 命令入口。仅在可信来源授权，网页直接接触调试接口。
- 修改先在页面预览；「实机预览」不写入 Flash，结束时点恢复或主动断开，强制关闭页面后临时效果可能保留到板上操作或重启。保存只在显式点击时执行；关闭断电记忆会记录关闭状态，其余设置下次启动使用默认值。USB 模式仅双人格镜像且记忆开启时可改，下次启动生效。超时不要重复保存，重新连接核对。
- 当前页面可见、无草稿且未临时预览时，每 2 秒同步本地偏好，不读占用目标芯片的 SWD。编辑中若实体触摸改变偏好，保存会拒绝，点击重新读取可丢弃草稿。板卡身份用于区分设备，不是加密认证。
- 内置灯效可收藏、导出 JSON。自定义动画独立导入导出，1–4 个六色关键帧，200–2000 ms/帧。实机限时播放，不写 Flash。蓝牙短连接使用 NUS，需浏览器和平台支持；蓝牙发送只支持内置灯效与定位，先退出菜单并按住实体键。仅 nearby 固件提供附近伙伴快照；固定伙伴仍是构建选项，不做绑定。
- 工具：触摸单次采样、串口文本收发（发送追加 CRLF，可切换 HEX 接收）、MIDI 输出试奏。切换页面释放串口。无浏览器固件烧录、后台常驻、无线 DAP 或无线串口。

## 从源码构建与验证

在 web 下使用 Node 22.12+、npm、带 wasm32 目标的 clang 与 wasm-ld。依赖固件源码，不能只复制 web 目录单独编译。

- `npm ci && npm run build`：生成 dist；`npm run dev` 用于开发，不缓存离线资源。
- `npx playwright install chromium && npm test`：测试生产产物，或通过 CHROMIUM 环境变量提供现有 Chromium 路径。测试服务器只监听回环地址，使用子路径 /moepcb/。WebHID、BLE、串口与 MIDI 测试为模拟传输，不代表实物验收。
- 仓库根目录：`./firmware/build.sh --no-prune` 构建标准镜像；带相同工具链运行 make 的 nearby 目标生成 firmware/build/nearby 下的发现版。两者文件同名，不可混用。实板烧录遵循仓库 AGENTS.md，先核对固件版本。
- `python3 -m unittest firmware.tools.test_panel_key firmware.tools.test_led_brightness firmware.tools.test_led_icy_star firmware.tools.test_led_transitions`
- `cc -Wall -Wextra -Werror -Ifirmware/dap firmware/tools/test_web_sequence.c -o /tmp/moepcb-seq && /tmp/moepcb-seq`

## USB 协议

WebHID 使用 1a86:8019、Usage Page FF00、report ID 0、64 字节输出；输入允许逻辑短包或补齐报告。以下均为十六进制，命令与应答均先加 80。设备身份 22 → 64 01 + 6 字节。临时控灯 23 A5 01 + 图案、亮度、定位；FF 保留原值。

- 25 读取，26 A5 01 + 6 字节旧值 + 6 字节新值，27 结束内置预览。偏好依次为图案、亮度、记忆、广播、触摸锁、启动人格。应答 67 01 + 状态 + 6 字节偏好 + 预览标志、当前人格、能力、子命令回显。状态 1 成功、2 菜单占用、3 非法参数、4 冲突、5 广播失败、6 保存失败。能力位 0/1/2 分别表示双人格、发现遥测和关键帧。
- 28 A5 01 + 帧数 + 每帧 tick 数 + 48 字节 RGB565 小端，逻辑顺序右上起顺时针；0 帧停止。应答 68 01 成功。每通道上限 64，3000 个渲染 tick 后退出。单帧 10 ms 标称，不是精密时钟。

灯效参考 [MoePCB](https://github.com/MizuhasiYukkie/MoePCB)。模型渲染使用 [Three.js](https://github.com/mrdoob/three.js)。页面使用 [React](https://github.com/facebook/react) 与 [Lucide](https://github.com/lucide-icons/lucide)，许可随 dist/NOTICE.txt 提供。


## 设计署名

[PCB:Mizuhasi Yukkie](https://github.com/MizuhasiYukkie/MOE-PCB) · [DAPLink:ylj2000](https://oshwhub.com/ylj2000/dap_v208_v305_open?code=AC-3f19f029eac24a3aa51cdf3ef71813f0) · [Fork:Sighthesia](https://github.com/Sighthesia/ReimuMoePCB_DAPLink)
