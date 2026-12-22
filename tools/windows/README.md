# Windows x64 离线环境（供打包者使用）

这是制作便携包的脚本，不是刷机入口。普通用户下载完整 Windows x64 安装包，**全部解压**到本地短路径，例如 `C:\CorsairLink`，双击 `START.cmd`。可先在该目录的命令提示符运行 `START.cmd --check`，只检查安装包，不访问串口。系统需已有对应的 USB 串口驱动。

## 构建

在仓库根目录使用 Python 3.10+ 和 `packaging>=24`。可在 macOS / Linux 上打包；首次构建需要联网。

```sh
python tools/windows/stage.py ../win-runtime --cache ../win-cache
# 复用已验证的下载缓存，离线构建另一份
python tools/windows/stage.py ../win-offline --cache ../win-cache --offline
```

输出目录必须是新目录。将其中的 `START.cmd` 和整个 `runtime/` 与公开版 `launcher.py`、`flash.py`、安装所需模块、已签名的公开模板、校验文件、公钥及许可说明放在同一层；此脚本不读取固件、连接卡、签名密钥或个人设置。不要把开发机的私有包混入发行版。

## 依赖与许可

- `pinned.json` 固定 Python 官方嵌入版、PyPI 的 wheel 及源码包。脚本核对每个文件的长度、SHA-256、目标 Windows AMD64 兼容性与依赖约束，不运行第三方构建脚本。
- CPython 的 `python314._pth` 不改动。启动器以隔离模式运行，显式加入安装包根目录，支持从任意工作目录启动。保持整个解压目录可信。
- `esptool`、`espsecure` 从官方源码包直接提取源文件，仅附带第 2 代刷写桩。NVS 生成工具使用官方 `esp-idf-nvs-partition-gen`。pySerial 许可来自对应版本源码包。
- 保留 `runtime/NOTICE.txt`、`runtime/LICENSE.txt`、各包的许可、源文件及 `runtime/pinned.json`。第三方组件适用各自的许可，不统一按项目 MIT 许可授权。
