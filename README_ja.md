# Beacon

[English](README.md) | [简体中文](README_zh.md)

Qt 6 Quick/QML で構築されたクロスプラットフォームの Minecraft ランチャー、[minecraft-launcher-kernel](third_party/minecraft-launcher-kernel) エンジンで駆動されています。

![Beacon ランチャー](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)
![ダウンロードページ](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)
![設定ページ](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

## 機能特性

- 🎮 **完全な Minecraft 起動パイプライン**（バージョン解決、アセット/ライブラリのダウンロード）
- 📦 **Mod ローダーインストール**（Fabric、Forge、NeoForge）
- 🔐 **Microsoft アカウント認証**（MSA）
- 🔍 **Mod / Modpack 検索とダウンロード**、Modrinth と CurseForge をサポート
- ☕ **Java ランタイム管理**と自動ダウンロード
- 🏠 **インスタンス管理**、インスタンスごとの設定をサポート
- 🎨 **システムに従ったテーマ**、スムーズなアニメーション
- 🔄 **Windows / Linux / macOS での自動更新**
- 🌐 **多言語サポート**（中国語、英語、日本語、フランス語）

## サポートプラットフォーム

| プラットフォーム | 最低バージョン | 最高テストバージョン | アーキテクチャ | 備考 |
|----------|----------------|----------------|--------------|-------|
| Windows | 10 (1809) | 11 | x86_64 (amd64)、**ARM64** ✅ | **非サポート** Windows 7/8/8.1 — Qt 6 は Windows 10+ を必要とします |
| Linux (deb) | Debian 13 / Ubuntu 25.10 / Ubuntu 26.04 LTS | — | x86_64、ARM64 | **のみ** Debian 13、Ubuntu 25.10、Ubuntu 26.04 LTS（またはそれ以降）は Qt 6.8+ を搭載。**非サポート** 旧リリース。**非サポート** 最新の Linux Mint。 |
| Linux (rpm) | Fedora 40 | — | x86_64、aarch64 | **非サポート** Fedora 39 以下（Qt 6.8 不足）。RHEL / CentOS は手動コンパイルが必要。 |
| Linux (arch) | Arch Linux | — | x86_64、aarch64 | ローリングリリース；常に Qt 6.x を持つ |
| Linux (tar.gz) | 任意の glibc ≥ 2.31 | — | x86_64、aarch64 | 汎用フォールバック；`./Beacon` を直接実行 |
| macOS | 12 | 27 | ARM64（ネイティブ）、x86_64 | **非サポート** macOS 11 以下 — Qt 6.8.3 は macOS 12+ を必要とします |

### Qt 6 バージョン情報

| ディストリビューション | リポジトリのデフォルト Qt 6 バージョン |
|--------|----------------------|
| Debian 13 (trixie) | 6.8.2 |
| Ubuntu 25.10 (kinetic) | 6.8.3 |
| Ubuntu 26.04 LTS (lunar) | 6.10.2 |
| Fedora 40 | 6.8.2 |
| Fedora 41 | 6.8.x+ |
| Arch Linux | ローリング（最新） |

## ダウンロードミラー

すべての Minecraft アセット、ライブラリ、Java ダウンロードは、ランチャーにバンドルされた `mirrors.json` で定義されたミラーを経由します：

| ミラー | Minecraft ライブラリ / アセット | Modrinth | Java |
|--------|-----------------------------|----------|------|
| bmclapi | `bmclapi2.bangbang93.com` | ✅ | — |
| mcbbs | `download.mcbbs.net` | ✅ | — |
| mcimirror | `mod.mcimirror.top` | ✅（フル CDN） | — |
| adoptium（フォールバック） | — | — | OpenJDK バイナリ |

ランチャーは起動時にすべてのミラーをプローブし、最速のものを選択します。**設定 → ダウンロード → ソース** でソースを変更できます。

## ユーザーインターフェース

### メイン画面
![メイン画面](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/main.png)

メイン画面では、すべての Minecraft インスタンスに簡単にアクセスでき、クイック起動オプションとインスタンス管理機能を提供します。

### ダウンロードページ
![ダウンロードページ](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/download.png)

Modrinth と CurseForge から Mod、Modpack、リソースパック、シェーダーパックを閲覧してダウンロードし、高度なフィルタリングオプションをサポートします。

### 設定ページ
![設定ページ](https://raw.githubusercontent.com/fuqicn/beacon/main/screenshots/settings.png)

詳細な Java、ゲーム起動、ダウンロード、外観設定でランチャー体験をカスタマイズします。

## 主要機能

### 1. インスタンス管理
- 複数の Minecraft インスタンスの作成と管理
- 各インスタンスは独自の設定、Java バージョン、Mod を持つことができます
- 異なる Minecraft バージョンと Mod ローダーをサポート

### 2. Mod と Modpack サポート
- Modrinth と CurseForge から Mod を検索してダウンロード
- ワンクリックで人気の Modpack をインストール
- 自動的な依存関係解決

### 3. Java 管理
- 自動 Java 検出とダウンロード
- カスタム Java パスのサポート
- システムリソースに基づいたメモリ割り当て最適化

### 4. リソース管理
- シェーダーパック、リソースパック、データパックのサポート
- 正しいディレクトリへの自動インストール
- インストールされたリソースのプレビューと管理

### 5. 更新システム
- ユーザー制御のインストールタイミングによる自動更新
- 3つのインストールモードのサポート：即時、終了時、次回起動
- クロスプラットフォーム更新メカニズム

### 6. クラッシュ診断
- 自動クラッシュレポート分析
- 一般的な問題（メモリ、Java バージョン、Mod 競合）の intelligent 識別
- ログと診断情報への簡単なアクセス

## ビルド

### 前提条件

- C++17 コンパイラ（GCC 10+、Clang 12+、MSVC 2022 17+）
- Qt 6.8+（Core、Network、Quick、Qml、QuickControls2、QuickDialogs2、Svg、Widgets）
- CMake 3.16+
- zlib

```bash
cmake -B build -S .
cmake --build build --target Beacon
```

またはワンラインビルドスクリプトを使用：

```bash
python pack.py
```

ランチャーカーネルは `third_party/minecraft-launcher-kernel` にバンドルされています。

### Linux パッケージング（ワンコマンド）

```bash
# Debian / Ubuntu（Apple Silicon Mac の arm64 もサポート）
python pack.py --build-dir build-deb

# Fedora / RHEL
podman run -v $(pwd):/workspace -w /workspace fedora:40 \
  bash -c 'dnf install -y cmake ninja rpm-build qt6-qtbase-devel && python pack.py --build-dir build-rpm'

# Arch Linux
python pack.py --build-dir build-arch
```

出力パッケージ：

| 形式 | ファイル名 | インストールコマンド |
|--------|-----------|----------------|
| Debian (.deb) | `BeaconLauncher-deb-amd64.deb` | `sudo dpkg -i BeaconLauncher-deb-amd64.deb` |
| RPM (.rpm) | `BeaconLauncher-redhat-x86_64.rpm` | `sudo dnf install BeaconLauncher-redhat-x86_64.rpm` |
| Arch (.pkg.tar.zst) | `BeaconLauncher-arch-x86_64.pkg.tar.zst` | `sudo pacman -U BeaconLauncher-arch-x86_64.pkg.tar.zst` |
| 通用 tarball | `beacon-1.0.4-linux-x86_64.tar.gz` | 展開して `./Beacon` を実行 |

### Windows パッケージング（ワンコマンド）

```powershell
# x86_64（デフォルト）
python pack.py --msvc

# ARM64（Surface Pro X、Snapdragon ラップトップ）
python pack.py --msvc --arch arm64 --build-dir build-arm
```

出力パッケージ：

| アーキテクチャ | 自己解凍ランチャー | アーカイブ | 説明 |
|-----|------------|----------|-----|
| x86_64 | `BeaconLauncher-windows-amd64.exe` | `beacon.zip` | すべての Windows 10/11 PC で実行 |
| **ARM64** | `BeaconLauncher-windows-arm64.exe` | `beacon.zip` | Surface Pro X、Snapdragon ラップトップで実行；すべての Qt + MSVC ランタイム DLL を含む |

自己解凍ランチャーはデータアーカイブを埋め込み、永続的なインストールディレクトリに展開します。
ARM64 ビルドは独自の MSVC C++ ランタイム（vcruntime、msvcp）を搭載しているため、個別の VC Redistributable インストールは不要です。

## データディレクトリ

| プラットフォーム | ランチャーデータディレクトリ |
|----------|------------------|
| Windows | `<exe>/../game/`（自己解凍更新後に保持） |
| Linux | `~/.local/share/beacon-launcher/` |
| macOS | `~/Library/Application Support/beacon-launcher/` |

永続ファイル：`.minecraft/`、`auth/`、`cache/`、`.runtime/`、`settings.ini`。

## ライセンス

Copyright (C) 2024-2026 fuqicn

このプログラムはフリーソフトウェアです：あなたはフリーソフトウェア財団が発表した GNU 一般公衆ライセンスの条件に基づいて、このプログラムを再頒布および/または変更することができます。ライセンスのバージョン3、または（あなたの選択による）それ以降のバージョンです。

このプログラムは有用であることを願って配布されていますが、**いかなる保証もありません**；適売性や特定目的への適合性についての黙示の保証さえありません。完全なテキストについては、[LICENSE](LICENSE) ファイルの GNU 一般公衆ライセンス全文を参照してください。

バンドルされたランチャーカーネル（`third_party/minecraft-launcher-kernel`）は MIT ライセンスでライセンスされています。詳細は [NOTICE](NOTICE) と `third_party/minecraft-launcher-kernel/LICENSE` を参照してください。

##謝辞

- opencode
- deepseek
- agnes

## スクリーンショット

さらに多くのスクリーンショットとデモビデオについては、[GitHub リポジトリ](https://github.com/fuqicn/beacon) をご覧ください。