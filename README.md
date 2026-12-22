# CorsairLink Mini

**ESP32-C5 车载 5 GHz 热点固件** · 1.0.0 · [MIT](LICENSE)

**直接刷开发板，不用编译。** [一键安装](#一键安装) · [设备选型图](#设备选型) · [无线参数与日志](docs/技术参考.md) · [从源码构建](#构建与安装)

A standalone 5 GHz access point for an ESP32-C5. Connect a phone and a head unit to the same local network, tune Wi-Fi settings and export diagnostics. No cloud, Internet uplink or receiver app included.

手机和车机都支持连接已有 Wi-Fi，却不适合由其中一端长期开热点？把 C5 接上 USB 电源，两端加入它的局域网即可。车机上仍需有支持这种组网方式的投屏软件，例如 DiPlay 的「已有 Wi-Fi」模式。

```text
手机  ◄── 5 GHz ──►  ESP32-C5 SoftAP  ◄── 5 GHz ──►  车机
                           │
                 本地管理 192.168.50.1
```

本项目只提供局域网。它不转发互联网流量，不是 CarPlay 接收器、车机刷机包或蓝牙音频驱动。热点正常不等于投屏会话已建立，也不保证特定帧率。

## 一键安装

| 系统 | 一键安装包 | 解压后启动 |
|---|---|---|
| Windows 10 / 11 x64 | [下载 Windows 离线包](https://github.com/SakaiIzumii/CorsairLink-Mini/releases/download/v1.0.0/CorsairLink-Mini-1.0.0-Windows-x64-USB-r1.zip) | 双击 `START.cmd`，已内置 Python 和刷机工具 |
| macOS | [下载 Mac 安装包](https://github.com/SakaiIzumii/CorsairLink-Mini/releases/download/v1.0.0/CorsairLink-Mini-1.0.0-macOS-USB-r1.zip) | 双击 `START.command`，需要 Python 3.10+，首次可能需联网 |

[校验文件 SHA256SUMS.txt](https://github.com/SakaiIzumii/CorsairLink-Mini/releases/download/v1.0.0/SHA256SUMS.txt) · [离线模拟器](https://github.com/SakaiIzumii/CorsairLink-Mini/releases/download/v1.0.0/CorsairLink-Mini-1.0.0-demo.html) · [全部附件](https://github.com/SakaiIzumii/CorsairLink-Mini/releases/tag/v1.0.0)

1. **只接开发板，不接车机。** 外接天线版先断电装好天线，再用 USB 数据线连接电脑。下载对应系统的 ZIP，完整解压后启动，不要选 GitHub 自动生成的 Source code。
2. 选 **1 识别开发板**，确认是 **ESP32-C5 rev 1.x、16 MB Flash**。选 **2 安装固件**，重新选择同一串口。输入大写 `YES` 后先备份整块 Flash，校验成功才会写入。安装会覆盖原系统、设置和日志。串口不稳定可改选 **3 低速安装**。
3. 看到「写入校验成功」后选 **6 打开连接卡目录**。打开与本次备份同名的 TXT，按卡片连接 `CorsairLink-XXXXXX`，手机和车机都保留这个无互联网连接。管理页：`http://192.168.50.1/`。
4. 停在 Connecting 时，按住 **IO28**，短按 **EN**，松开 IO28。启动异常选 **4** 看摘要，需恢复原板备份选 **5**。[端口、备份和恢复说明](docs/USB安装.txt)

> 每次安装都在电脑上生成独立的热点名和密码。不要直接刷 ZIP 内的裸 BIN，缺少安装器写入的配置，热点不会启动。请勿分享连接卡或 Flash 备份。安装包是 **USB 首刷 / 重装**，不是 OTA；已有个人签名版不需要为了这次发布重刷。

## 设备选型

[![ESP32-C5E-MINI V1.0 正反面、EN 与 IO28、外接天线座和双频 FPC 天线](docs/hardware-selection.jpg)](docs/hardware-selection.jpg)

- **开发板**：搜索 `ESP32-C5E-MINI V1.0 N16R8`。图中是约 21 × 18 mm、USB-C、16 MB Flash + 8 MB PSRAM 的版本。别把 ESP32-C3、S3 或 8 MB Flash 版本当成同一款。
- **天线**：图示为双频 FPC，标称 5 dBi、50 × 14 mm、IPX，覆盖 2400–2500 和 4900–5900 MHz。关键是覆盖 **5 GHz**，不是必须买 5 dBi；只标 2400–2500 MHz 的不适用。不同批次请核对天线座规格和射频通路。
- 商品截图仅供辨认型号，原图权利归原权利人；点图可放大。实际芯片修订和 Flash 容量以菜单识别为准。

## 功能与硬件

- **硬件**：ESP32-C5 rev 1.x，16 MiB Flash（DIO 80 MHz），可选 Quad PSRAM。外接天线版需在断电时接好匹配 5 GHz 的天线，确认板上射频通路正确。
- **无线**：仅 5 GHz SoftAP，WPA2-PSK/CCMP，最多 4 个终端。区域配置为 CN，主信道 149 / 153 / 157 / 161，请在符合当地规定的环境中使用。
- **调校**：新装默认 149 信道、兼容 20 MHz、实时缓冲。可比较 AC、混合协议和 HT40 等设置。更改网络后有 120 秒试用窗口，可撤回。
- **记录**：标记卡顿，查看信号、关联、重试、接收溢出和空闲任务统计。最近 6 次有记录的启动保留摘要。半秒级明细仅保留在内存，换档或断电前导出。
- **维护**：USB 安装前备份、签名 OTA、双应用分区和未确认回退。项目不烧写安全熔丝，不开启硬件 Secure Boot 或 Flash 加密。

## 离线预览

无需开发板或 ESP-IDF。在仓库根目录使用 Python 3.10+：

```sh
python3 demo/render.py demo.html
```

用浏览器打开生成的 `demo.html`，可以模拟冷启动、信号下降、断线重连和恢复。下图来自模拟器，不是实车测量。

<img src="docs/dashboard.png" alt="CorsairLink 离线模拟器：两台设备、信号趋势与首次就绪时间" width="760">

## 构建与安装

以下是**个人源码版**构建流程，使用上方一键安装包请跳过。本地构建会生成自己的 Wi-Fi 配置和 OTA 签名密钥，与公开 USB 版的签名身份不同。制作无预置口令的分发包见 [公开打包说明](docs/公开打包.md)。若要给已有设备继续签发 OTA，在运行配置脚本前先从自己的离线备份恢复完整的 `private/` 目录。新生成的密钥无法为旧签名设备签发升级。

### 1. 准备 ESP-IDF

下面以 macOS / Linux 的 Bash 环境为例。请先安装 ESP-IDF 主机依赖（Git、Python、CMake、Ninja 等）。本版诊断使用特定版本的驱动统计接口，固定 ESP-IDF 的提交及其子模块，不建议直接替换为最新分支。

```bash
git clone https://github.com/SakaiIzumii/CorsairLink-Mini.git
cd CorsairLink-Mini
git clone --branch release/v6.1 --no-checkout https://github.com/espressif/esp-idf.git ../esp-idf-cl
(
  cd ../esp-idf-cl
  git checkout --detach f055aa2808c74600d73215977dc53365f2b4010d
  git submodule update --init --recursive
  ./install.sh esp32c5
)
. ../esp-idf-cl/export.sh
```

如果已装相同版本，激活对应环境即可。构建和发布需要 Python 3.10+、`cryptography` 与 `esptool==5.7.0`；请使用 IDF 的独立 Python 环境。

### 2. 配置、编译和离线校验

```bash
umask 077
python configure.py
# 可选：在本机修改 private/access.json，再次运行 python configure.py
idf.py build
python -B tests/run.py --image build/corsairlink.bin
python -B tools/release.py usb ../my-private-usb
python ../my-private-usb/flash.py --check
```

初次配置会生成随机 Wi-Fi 密码及本地 RSA-3072 密钥。请将 `private/` 加密离线备份。打包输出必须是不存在的新目录。**不要公开私钥、连接卡、二维码、生成的头文件、个人固件 / USB 包或 Flash 备份。** 个人构建的镜像包含该次构建的初始 Wi-Fi 凭据。

### 3. 首次安装

只把目标开发板接到电脑，不连接汽车。用以下第一条命令识别芯片和 Flash（会复位，不写入），核对板型和端口后再运行第二条：

```bash
python ../my-private-usb/flash.py --probe
python ../my-private-usb/flash.py
```

安装器可列出 macOS 和 Windows 的 USB 串口；其他环境请显式指定 `--port` 和实际串口。安装需输入大写 `YES`，会先备份，随后覆盖原程序、设置和行程记录。不要把 USB 合并镜像写到地址零。详见 [USB 安装与恢复](docs/先读我.txt)。

### 4. 联网与升级

1. 按生成的私人连接卡接入热点，手机和车机均选择保留无互联网连接。打开 `http://192.168.50.1/` 核对两台设备均已获址。
2. 只允许可信设备接入。管理页为本地 HTTP，**没有独立管理口令**；热点内的设备可以改网和重启。签名验证固件来源，不验证操作者身份。
3. 后续构建同一签名者的更高版本，再用 `python tools/release.py ota ../my-next-ota` 生成私人 OTA 包。网页只上传 OTA 应用文件，重连后 180 秒内确认保留。详见 [升级与家庭测试](docs/升级与家庭测试.txt)。

## 验证与贡献

在没有开发板的环境中也可以运行以下回归。需要 Python、Clang 和 Node.js；这些测试不能验证真实射频表现。

```bash
CC=clang python3 -B tests/run.py
python3 -B tests/radio080.py
python3 -B tests/bench_test.py
node tests/stats.cjs
```

- [技术参考](docs/技术参考.md)：缓冲配置、分区、恢复、统计字段和完整回归命令。
- [一键实测](docs/一键实测说明.txt)：使用 Mac 与手机对照不同设置；手动双端测试入口为 `tools/bench/bench.py`。
- [实车对照](docs/实车对照测试.md)：请在驻车状态下测试，报告问题时说明板型、版本、模式、信道、复现动作与相对时间。只提交必要的脱敏字段，勿公开位置、设备标识和私人配置。

欢迎提交 issue 和 pull request。项目自有代码采用 [MIT 许可证](LICENSE)。商品截图不在代码许可范围内。ESP-IDF、无线驱动、Python 和其他依赖遵循各自许可证，见发行包内的许可文件。项目与车辆厂商、Apple 或 DiPlay 无官方关联。
