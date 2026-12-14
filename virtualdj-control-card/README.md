# VirtualDJ Network Control Card for FoloToy AI Passport

基于 **FoloToy AI Passport**（ESP32-C3 · 8 MB Flash · 无 PSRAM · 240×320 竖屏 · 三实体按键）开发的 **VirtualDJ Network Master 轨道实时监视器与迷你遥控器**。

采用**黑白极简**界面排版，将 **80×80 全彩专辑封面**作为整屏唯一彩色视觉焦点，支持中文/日文/拉丁曲目元数据渲染、SoftAP 手机网页一站式配网，以及独立防误触遥控页。

---

## 核心功能

- **实时 Master / Deck 监控（`NOW PLAYING`）**
  - 单次 HTTP/1.0 复合 `VDJScript` 查询，低延迟同步当前主输出轨道（支持自动识别 `M·D1` / `M·D2` 或手动切换查看 `DECK 1` / `DECK 2`）：
  - **歌名 / 作者 / 专辑**（内置 4,728 字形 Noto Sans SC 16 px 4 bpp 字库，覆盖 ASCII、GB2312 一级汉字、常用繁体与日文假名/音乐汉字、拉丁重音及中日标点）
  - **实时 BPM / Pitch 变速比 / 调性（KEY） / LOOP 循环状态**
  - **4 拍节拍条（Beat Bar）** + **实时 VU 电平表**
  - **播放进度条 / 已播时长 / 剩余时长**（播放中剩余 ≤ 30 秒自动切为反白胶囊预警）
  - 顶部右上角实时电池电量显示（`bsp_battery_soc()`，不可用时自动隐藏）
- **曲目详情页（`TRACK SPECIFICATION`）**
  - 完整展示标题、歌手、专辑、曲风、实时/原速 BPM 与 Pitch 对照、VirtualDJ 服务器地址、封面桥接状态与 Wi-Fi RSSI。
- **独立防误触遥控页（`REMOTE COMMANDS`）**
  - 主屏与详情页绝不发送控制指令，切入遥控页后可向当前监视轨道发送：
    - `PLAY / PAUSE`（`play_pause`）
    - `LOOP 4 BEATS`（`loop 4`）
    - `LOOP TOGGLE`（`loop`）
    - `BEATJUMP -4` / `BEATJUMP +4`
    - `SYNC TEMPO`（`sync`）
    - `CUE STOP`（`cue_stop`）
- **SoftAP 手机网页一站式配网（`NETWORK & SYSTEM`）**
  - 首次开机无配置自动开启开放热点 **`Passport-VDJ`**（支持 Captive Portal 弹窗，地址 `http://192.168.4.1`）。
  - 一次填完 **2.4 GHz Wi-Fi、VirtualDJ PC IP、端口、可选 Bearer 密码、封面桥接端口**；实测 STA 连网成功后写入 NVS（失败保留旧配置），随后自动关闭热点切回纯 STA 模式释放内存。
- **80×80 全彩专辑封面传输**
  - 切歌或切 Deck 时按需向本机轻量桥接脚本拉取 80×80 小端 RGB565 原生位图（固定 12,800 字节，零设备端 JPEG 解码开销）；未启动脚本或歌曲无封面时自动回退为黑白极简同心圆黑胶占位图。

---

## 三键交互说明

| 页面 | `UP` 短按 | `DOWN` 短按 | `OK` 短按 | `OK` 长按 |
| --- | --- | --- | --- | --- |
| `NOW PLAYING` / `DETAILS` | 上一页 | 下一页 | 切换监视轨道（`MASTER` → `DECK 1` → `DECK 2`） | 直达 `SETUP` |
| `REMOTE COMMANDS` | 上移指令 | 下移指令 | 发送选中指令 | 返回 `NOW PLAYING` |
| `NETWORK & SYSTEM` | 调节亮度（25/50/75/100%） | 返回 `NOW PLAYING`（热点关闭时） | 开启/关闭 SoftAP 配网热点 | 关闭热点并返回 `NOW PLAYING` |

- **全局快捷键**：任意页面长按 `UP` 调节背光亮度并持久化到 NVS；在 `REMOTE` 页长按 `DOWN` 进入 `SETUP`。

---

## 快速使用

### 1. 在 VirtualDJ 启用 Network Control 插件
1. 打开 VirtualDJ → **Config → Extensions → Effects → Other**，安装 **Network Control** 插件。
2. 在主面板 Master Effect 的 Auto-Start 中启用 **Network Control**，点击设置齿轮记下监听端口（如 `80` 或 `18888`）与可选密码。
3. 确保 Windows 防火墙允许局域网访问该端口。

### 2. 为 AI Passport 配网
1. 设备首次启动进入配网模式（或在任意页面长按 `OK` 进入 `SETUP` 后短按 `OK` 开启热点）。
2. 手机连接 Wi-Fi **`Passport-VDJ`**，浏览器打开 **`http://192.168.4.1`**。
3. 填入路由器 **2.4 GHz Wi-Fi**、电脑局域网 IP、VirtualDJ 端口、可选 Bearer 密码和封面桥接端口（默认 `8081`，不启用填 `0`），点击 **TEST & SAVE**。

### 3. （可选）启动电脑端彩色封面桥接脚本
需要 Python 3 和 Pillow（无需额外安装音频标签库，内置 MP3 `ID3v2 APIC`、FLAC `PICTURE`、M4A/MP4 `covr` 解析与同目录 `cover.jpg` 回退）：

```bash
python tools/vdj_cover_bridge.py --vdj-port 18888 --port 8081
# 若 VirtualDJ 设置了 Bearer 密码：
python tools/vdj_cover_bridge.py --vdj-port 18888 --token YOUR_PASSWORD --port 8081
```

---

## 构建与验证

基线环境为 **ESP-IDF v5.5.3**（目标芯片 `esp32c3`，8 MB Flash，无 PSRAM）。

```bash
# 运行静态检查与全部宿主机测试（含协议解析、状态机、字库覆盖与封面桥接单测）
./tools/validate.sh --static

# 构建并校验可从 0x0 直接刷写的合并固件 build/FoloToy-AI-Passport-full.bin
./tools/validate.sh --firmware

# 如需重新生成并逐像素自校验 16px 中文字库
python tools/gen_cjk_font.py
```

上游平台文档与硬件设计规范参见 [`docs/README.zh_CN.md`](docs/README.zh_CN.md) 与 [`AGENTS.zh_CN.md`](AGENTS.zh_CN.md)。
