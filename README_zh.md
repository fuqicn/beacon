# Beacon

[English](README.md)

一个基于 Qt 6 Quick/QML 构建的跨平台 Minecraft 启动器，由 [minecraft-launcher-kernel](third_party/minecraft-launcher-kernel) 引擎驱动。

![Beacon 启动器](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)
![下载页面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)
![设置页面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

## 功能特性

- 🎮 **完整的 Minecraft 启动流程**（版本解析、资源/库下载）
- 📦 **Mod 加载器安装**（Fabric、Forge、NeoForge）
- 🔐 **Microsoft 账户认证**（MSA）
- 🔍 **Mod / 整合包搜索与下载**，支持 Modrinth 和 CurseForge
- ☕ **Java 运行时管理与自动下载**
- 🏠 **实例管理**，支持每个实例独立设置
- 🎨 **跟随系统主题**，带有流畅动画
- 🔄 **Windows / Linux / macOS 自动更新**
- 🌐 **多语言支持**（中文、英文、日文、法文）

## 支持平台

| 平台 | 最低版本 | 最高测试版本 | 架构 | 备注 |
|----------|----------------|----------------|--------------|-------|
| Windows | 10 (1809) | 11 | x86_64 (amd64)、**ARM64** ✅ | **不支持** Windows 7/8/8.1 — Qt 6 要求 Windows 10+ |
| Linux (deb) | Debian 13 / Ubuntu 25.10 / Ubuntu 26.04 LTS | — | x86_64、ARM64 | **仅** Debian 13、Ubuntu 25.10 和 Ubuntu 26.04 LTS（或更新版本）内置 Qt 6.8+。**不支持**更旧的发行版。**不支持**最新的 Linux Mint。 |
| Linux (rpm) | Fedora 40 | — | x86_64、aarch64 | **不支持** Fedora 39 及以下版本（缺少 Qt 6.8）。RHEL / CentOS 需要手动编译。 |
| Linux (arch) | Arch Linux | — | x86_64、aarch64 | 滚动更新；始终拥有 Qt 6.x |
| Linux (tar.gz) | 任意 glibc ≥ 2.31 | — | x86_64、aarch64 | 通用备用方案；直接运行 `./Beacon` |
| macOS | 12 | 27 | ARM64（原生）、x86_64 | **不支持** macOS 11 及以下版本 — Qt 6.8.3 要求 macOS 12+ |

### Qt 6 版本说明

| 发行版 | 仓库中的默认 Qt 6 版本 |
|--------|----------------------|
| Debian 13 (trixie) | 6.8.2 |
| Ubuntu 25.10 (kinetic) | 6.8.3 |
| Ubuntu 26.04 LTS (lunar) | 6.10.2 |
| Fedora 40 | 6.8.2 |
| Fedora 41 | 6.8.x+ |
| Arch Linux | 滚动更新（最新版） |

## 下载镜像

所有 Minecraft 资源、库和 Java 下载均通过 `mirrors.json`（捆绑在启动器中）中定义的镜像路由：

| 镜像 | Minecraft 库 / 资源 | Modrinth | Java |
|--------|-----------------------------|----------|------|
| bmclapi | `bmclapi2.bangbang93.com` | ✅ | — |
| mcbbs | `download.mcbbs.net` | ✅ | — |
| mcimirror | `mod.mcimirror.top` | ✅（完整 CDN） | — |
| adoptium（备用） | — | — | OpenJDK 二进制文件 |

启动器会在启动时探测所有镜像并选择最快的。您可以在 **设置 → 下载 → 源** 中更改来源。

## 用户界面

### 主界面
![主界面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)

主界面提供对所有 Minecraft 实例的便捷访问，包含快速启动选项和实例管理功能。

### 下载页面
![下载页面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)

从 Modrinth 和 CurseForge 浏览并下载模组、整合包、资源包和光影包，支持高级筛选选项。

### 设置页面
![设置页面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

通过详细的 Java、游戏启动、下载和外观设置来自定义您的启动器体验。

## 核心功能

### 1. 实例管理
- 创建和管理多个 Minecraft 实例
- 每个实例可以有自己的设置、Java 版本和模组
- 支持不同的 Minecraft 版本和模组加载器

### 2. 模组与整合包支持
- 从 Modrinth 和 CurseForge 搜索和下载模组
- 一键安装热门整合包
- 自动依赖解析

### 3. Java 管理
- 自动 Java 检测和下载
- 支持自定义 Java 路径
- 基于系统资源的内存分配优化

### 4. 资源管理
- 支持光影包、资源包和数据包
- 自动安装到正确的目录
- 预览和管理已安装的资源

### 5. 更新系统
- 自动更新，用户控制安装时机
- 支持三种安装模式：立即、关闭时或下次启动
- 跨平台更新机制

### 6. 崩溃诊断
- 自动崩溃报告分析
- 智能识别常见问题（内存、Java 版本、模组冲突）
- 轻松访问日志和诊断信息

## 构建

### 前置条件

- C++17 编译器（GCC 10+、Clang 12+、MSVC 2022 17+）
- Qt 6.8+（Core、Network、Quick、Qml、QuickControls2、QuickDialogs2、Svg、Widgets）
- CMake 3.16+
- zlib

```bash
cmake -B build -S .
cmake --build build --target Beacon
```

或者使用单行构建脚本：

```bash
python pack.py
```

启动器内核捆绑在 `third_party/minecraft-launcher-kernel` 中。

### Linux 打包（一条命令）

```bash
# Debian / Ubuntu（Apple Silicon Mac 上的 arm64 也支持）
python pack.py --build-dir build-deb

# Fedora / RHEL
podman run -v $(pwd):/workspace -w /workspace fedora:40 \
  bash -c 'dnf install -y cmake ninja rpm-build qt6-qtbase-devel && python pack.py --build-dir build-rpm'

# Arch Linux
python pack.py --build-dir build-arch
```

输出包：

| 格式 | 文件名 | 安装命令 |
|--------|-----------|----------------|
| Debian (.deb) | `BeaconLauncher-deb-amd64.deb` | `sudo dpkg -i BeaconLauncher-deb-amd64.deb` |
| RPM (.rpm) | `BeaconLauncher-redhat-x86_64.rpm` | `sudo dnf install BeaconLauncher-redhat-x86_64.rpm` |
| Arch (.pkg.tar.zst) | `BeaconLauncher-arch-x86_64.pkg.tar.zst` | `sudo pacman -U BeaconLauncher-arch-x86_64.pkg.tar.zst` |
| 通用压缩包 | `beacon-1.0.4-linux-x86_64.tar.gz` | 解压后运行 `./Beacon` |

### Windows 打包（一条命令）

```powershell
# x86_64（默认）
python pack.py --msvc

# ARM64（Surface Pro X、Snapdragon 笔记本）
python pack.py --msvc --arch arm64 --build-dir build-arm
```

输出包：

| 架构 | 自解压启动器 | 数据压缩包 | 说明 |
|-----|------------|----------|-----|
| x86_64 | `BeaconLauncher-windows-amd64.exe` | `beacon.zip` | 适用于所有 Windows 10/11 电脑 |
| **ARM64** | `BeaconLauncher-windows-arm64.exe` | `beacon.zip` | 适用于 Surface Pro X、Snapdragon 笔记本；包含所有 Qt 和 MSVC 运行时 DLL |

自解压启动器将数据压缩包嵌入其中，并解压到持久化的安装目录。
ARM64 版本附带自己的 MSVC C++ 运行时（vcruntime、msvcp），无需单独安装 VC Redistributable。

## 数据目录

| 平台 | 启动器数据目录 |
|----------|------------------|
| Windows | `<exe>/../game/`（在自解压更新后保留） |
| Linux | `~/.local/share/beacon-launcher/` |
| macOS | `~/Library/Application Support/beacon-launcher/` |

持久化文件：`.minecraft/`、`auth/`、`cache/`、`.runtime/`、`settings.ini`。

## 许可证

版权所有 (C) 2024-2026 fuqicn

本程序是自由软件：您可以根据自由软件基金会发布的 GNU 通用公共许可证的条款重新分发和/或修改它，无论是许可证的第 3 版，还是（根据您的选择）任何更新版本。

本程序分发时希望它会有用，但**没有任何担保**；甚至没有对适销性或特定用途适用性的暗示担保。有关完整文本，请参阅 [LICENSE](LICENSE) 文件中的 GNU 通用公共许可证全文。

捆绑的启动器内核（`third_party/minecraft-launcher-kernel`）根据 MIT 许可证授权。详情请参见 [NOTICE](NOTICE) 和 `third_party/minecraft-launcher-kernel/LICENSE`。

## 致谢

- opencode
- deepseek
- agnes

## 截图

更多截图和演示视频，请访问我们的 [GitHub 仓库](https://github.com/fuqicn/beacon)。