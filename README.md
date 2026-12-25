# Retro-Go for TRIMUI MODEL S

A fast, bare-metal Retro-Go firmware and music player for the **TRIMUI MODEL S** — boots directly from microSD in under a second with no Linux overhead.

**TRIMUI MODEL S** 向けのベアメタル Retro-Go 移植版＆音楽プレイヤーです。Linux を使わず microSD から約 1 秒未満で高速起動します。

<p align="center">
  <img src="docs/top-menu.png" alt="Retro-Go for TRIMUI MODEL S Top Menu" width="480">
</p>

<p align="center">
  <a href="#english">English</a> · <a href="#japanese">日本語</a> · <a href="#building-from-source">Build</a> · <a href="#license--credits">License</a>
</p>

---

<a id="english"></a>

## English

### Highlights

- **Instant Bare-Metal Boot & Auto-Resume** — Powers straight into your last game in under a second. Hold `MENU` on boot to open the launcher.
- **100% Safe for Stock Firmware** — Boots entirely from microSD and never modifies the internal SPI flash. Remove the card to return to stock at any time.
- **8-bit / 16-bit / 32-bit Emulation** — Smooth performance on the F1C200S with NES, GB/GBC, SNES (including SA-1 & SuperFX), GBA (with ARM dynarec & built-in open-source BIOS), Mega Drive / Genesis, Game Gear / Master System, and PC Engine.
- **Built-in Music Player with USB-C DAC Support** — Plays MP3, FLAC, SPC, NSF (incl. VRC7/VRC6/FDS/MMC5/N163/S5B & `.m3u`), and PSF1 (`.psf` / `.minipsf` + `.psflib`) files with automatic USB-C DAC (UAC 1.0 / 2.0) switching, 48 kHz stereo output, 18-band FFT visualizer with peak hold, and a screen-off pocket mode.
- **Comfortable UX** — Background save states when opening `MENU`, D-pad key repeat across all menus, battery save (`.srm`) support, per-system scaling & filter settings, Japanese filename support, and Retro-Go compatible themes.
- **Simple Setup & Updates** — Flash the release image once (auto-expands FAT32 to full card capacity on first boot); future updates only require replacing `RETROGO.BIN`.

### Supported Systems

| System | Extensions | Core | Notes |
| --- | --- | --- | --- |
| NES / Famicom | `.nes` | Nofrendo | Expansion audio (Sunsoft 5B), `.srm` saves |
| Game Boy / Color | `.gb`, `.gbc` | Gnuboy | `.srm` saves |
| Super NES / SFC | `.sfc`, `.smc` | `snes9x2005` | SA-1, SuperFX, DSP1–4, C4, SPC7110, S-DD1; per-game sound quality option |
| Game Boy Advance | `.gba` | `gpSP` | ARM dynarec, up to 32 MB ROMs, built-in open-source BIOS (optional `/bios/gba_bios.bin`) |
| Mega Drive / Genesis | `.md`, `.gen`, `.smd` | `Genesis-Plus-GX` | 6-button pad, YM2612 + PSG, `.srm` saves |
| Game Gear / Master System | `.gg`, `.sms` | `Genesis-Plus-GX` | YM2413 FM audio, `.srm` saves |
| PC Engine / TurboGrafx-16 | `.pce` | PCE-GO | HuCard only |
| Music Player | `.mp3`, `.flac`, `.spc`, `.nsf` / `.m3u`, `.psf` / `.minipsf` | Built-in | Auto USB-C DAC switching, 18-band FFT visualizer + peak hold, silence auto-skip, screen-off mode |
| PlayStation *(Optional)* | `.cue`, `.iso`, `.pbp`, `.bin`, `.img` | `PCSX ReARMed` | Launches via `RGApps` mini-Linux runtime (see [Optional RGApps Setup](#optional-rgapps-setup-playstation--easyrpg)) |
| EasyRPG *(Optional)* | `<game>/RPG_RT.ldb` | `EasyRPG Player` | RPG Maker 2000/2003 via `RGApps` mini-Linux runtime; shared RTP in `/Roms/easyrpg/rtp/` |

### Installation & Updating

#### First-Time Setup
1. Download `retro-go-model-s.img.zip` from **[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)**.
2. Flash it to a microSD card using **Rufus**, **balenaEtcher**, **Raspberry Pi Imager**, or `dd` *(all existing data on the card will be erased)*.
3. Insert the microSD card into your TRIMUI MODEL S and power it on. On first boot, it automatically expands the FAT32 partition to fill the card and creates the `/Roms/` folders.
4. Power off, copy your ROMs and music files into `/Roms/<system>/` on a PC, and enjoy.

#### Updating
Download the latest `RETROGO.BIN` from **[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)** and overwrite `/RETROGO.BIN` on the root of your microSD card. Your ROMs, saves, and settings are preserved.

<a id="optional-rgapps-setup-playstation--easyrpg"></a>

#### Optional RGApps Setup (PlayStation & EasyRPG)
PlayStation and EasyRPG run via an optional mini-Linux runtime (`RGApps`). Because stock firmware files cannot be redistributed, Retro-Go sets up `RGApps` **directly on your TRIMUI MODEL S** — no PC build tools or Docker required.

> **Note:** Bare-metal Retro-Go features (auto-resume, background save states, and the Retro-Go in-game `MENU`) do not apply while running Linux apps. Exiting an app returns to the same entry in the launcher.

1. Make sure your microSD card has at least **200 MB of free space**, and place the following **3 files** in the **root (`/`)**:
   - Official TRIMUI MODEL S factory recovery image `V0.108` (e.g. `trimui_modelS_dark_V0.108.img`)
   - `MinUI-20210806-0.zip` from [MinUI-Legacy-Trimui-Model-S v1.7.6](https://github.com/shauninman/MinUI-Legacy-Trimui-Model-S/releases/tag/v1.7.6)
   - `rgapps-base.zip` from **[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)**
2. Boot into the Retro-Go TopMenu, press `MENU` → **`Setup RGApps`** → **`Start setup`**.
   *(The `Setup RGApps` option appears automatically only when all 3 files are present in `/`.)*
3. Wait until extraction and verification finish *(do not power off)*. Once complete, the **3 setup files in `/` are deleted automatically**.
4. Copy your games and optional data:
   - **PlayStation**: discs into `/Roms/psx/` (or `/Roms/ps/`), optional BIOS into `/RGApps/psx/bios/`
   - **EasyRPG**: each game folder (containing `RPG_RT.ldb`) into `/Roms/easyrpg/<game>/`, shared RTP into `/Roms/easyrpg/rtp/`

### SD Card Layout

```text
/
├── RETROGO.BIN                 # Main firmware
├── bios/
│   └── gba_bios.bin            # Optional official GBA BIOS
├── retro-go/
│   └── themes/<theme-name>/    # Optional Retro-Go compatible themes
└── Roms/
    ├── nes/  (or fc/)          # .nes
    ├── gb/                     # .gb
    ├── gbc/                    # .gbc
    ├── snes/ (or sfc/)         # .sfc, .smc
    ├── gba/                    # .gba
    ├── md/                     # .md, .gen, .smd
    ├── gg/                     # .gg
    ├── sms/                    # .sms
    ├── pce/                    # .pce
    ├── psx/  (or ps/)          # Optional (RGApps): .cue, .iso, .pbp, .bin, .img
    ├── easyrpg/                # Optional (RGApps): <game>/RPG_RT.ldb, rtp/
    └── music/                  # .mp3, .flac, .spc, .nsf/.m3u, .psf/.minipsf (subfolders supported)
```

### Controls

- **Power On**: Auto-resume last game / Hold `MENU` while powering on to open the launcher.
- **Launcher**: `D-Pad` Navigate · `A` Open / Launch · `B` Back · `SELECT` Refresh · `X` Input & LCD test · `MENU` Global options
- **In-Game**:
  - `MENU` — Open in-game menu (automatically saves state in the background)
  - **GBA**: `X` / `Y` = Turbo A / Turbo B
  - **Mega Drive / Genesis (6-button)**: `Y`=A, `B`=B, `A`=C, `L`=X, `X`=Y, `R`=Z, `START`=START, `SELECT`=MODE
- **Music Player**:
  - `L` / `R` — Volume (saved separately for USB DAC and built-in speaker)
  - Control panel — Prev / Play-Pause / Next / Repeat mode / Screen Off / Exit
  - In screen-off mode, press `MENU` to wake the display. Unplugging a USB-C DAC pauses playback automatically.

---

<a id="japanese"></a>

## 日本語

### 主な特徴

- **ベアメタル超高速起動＆オートレジューム** — Linux を経由せず microSD から約 1 秒未満で起動し、前回遊んでいたゲームの続きからそのまま再開できます。`MENU` を押しながら電源を入れるとランチャーが開きます。
- **本体フラッシュ無改変で安全** — microSD のみで動作し、本体内蔵 SPI フラッシュの純正ファームウェアは一切書き換えません。カードを抜けばいつでも純正環境に戻ります。
- **主要レトロゲーム機を幅広くカバー** — NES / FC、GB / GBC、SNES / SFC（SA-1・SuperFX 等対応）、GBA（ARM dynarec 搭載・オープンソース BIOS 内蔵）、メガドライブ、ゲームギア / マスターシステム、PC エンジンに対応します。
- **USB-C DAC 対応の音楽プレイヤー内蔵** — MP3 / FLAC / SPC / NSF（VRC7 等の全拡張音源・`.m3u` 対応）/ PSF1（`.psf`・`.minipsf` + `.psflib`）再生に対応。USB-C DAC（UAC 1.0 / 2.0）を挿すだけで 48 kHz ステレオ出力へ自動切替され、ピークホールド付き 18 バンド FFT ビジュアライザや画面消灯モードにより超小型プレイヤーとしても使えます。
- **快適なプレイ機能** — ゲーム中に `MENU` を開くとバックグラウンドで高速ステート保存（操作を止めません）。メニュー全般での十字キーリピート、`.srm` バッテリーセーブ、機種別の画面スケーリング・フィルタ設定、日本語ファイル名表示、[Retro-Go 互換テーマ](https://github.com/ducalex/retro-go/blob/master/THEMING.md)に対応します。
- **かんたん導入＆アップデート** — 初回はリリースイメージを microSD に書き込んで起動するだけ（初回起動時に FAT32 をカード全容量へ自動拡張）。アップデートは `RETROGO.BIN` を上書きするだけで完了します。

### 対応プラットフォーム

| 機種 | 拡張子 | コア | 備考 |
| --- | --- | --- | --- |
| NES / ファミコン | `.nes` | Nofrendo | Sunsoft 5B 拡張音源、`.srm` セーブ対応 |
| Game Boy / Color | `.gb`, `.gbc` | Gnuboy | `.srm` セーブ対応 |
| Super NES / SFC | `.sfc`, `.smc` | `snes9x2005` | SA-1 / SuperFX / DSP1–4 / C4 / SPC7110 / S-DD1、ゲーム別音質切替対応 |
| Game Boy Advance | `.gba` | `gpSP` | ARM dynarec、最大 32 MB ROM、オープンソース BIOS 内蔵（`/bios/gba_bios.bin` 任意対応） |
| メガドライブ / Genesis | `.md`, `.gen`, `.smd` | `Genesis-Plus-GX` | 6 ボタンパッド、YM2612 + PSG、`.srm` セーブ対応 |
| ゲームギア / マスターシステム | `.gg`, `.sms` | `Genesis-Plus-GX` | YM2413 FM 音源、`.srm` セーブ対応 |
| PC エンジン | `.pce` | PCE-GO | HuCard のみ対応 |
| 音楽プレイヤー | `.mp3`, `.flac`, `.spc`, `.nsf` / `.m3u`, `.psf` / `.minipsf` | 内蔵 | USB-C DAC 自動切替、18 バンド FFT + ピークホールド、無音検出次曲、画面消灯モード |
| PlayStation *(任意)* | `.cue`, `.iso`, `.pbp`, `.bin`, `.img` | `PCSX ReARMed` | `RGApps` ミニ Linux 経由で起動（[RGApps セットアップ](#optional-rgapps-setup-ja)参照） |
| EasyRPG *(任意)* | `<ゲーム>/RPG_RT.ldb` | `EasyRPG Player` | RPG ツクール 2000/2003（`RGApps` 経由）。共通 RTP は `/Roms/easyrpg/rtp/` |

### インストール・アップデート

#### 初回セットアップ
1. **[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)** から `retro-go-model-s.img.zip` をダウンロードします。
2. **Rufus** / **balenaEtcher** / **Raspberry Pi Imager** / `dd` などで microSD カードに書き込みます（Rufus は `.img.zip` をそのまま指定可能。*カード内の既存データは消去されます*）。
3. microSD を TRIMUI MODEL S に挿して電源を入れます。初回起動時に自動で FAT32 領域がカード全容量へ拡張され、`/Roms/` フォルダが作成されます。
4. 起動後に電源を切り、PC で `/Roms/<機種>/` に ROM や音楽ファイルをコピーすれば準備完了です。

#### アップデート
**[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)** から最新の `RETROGO.BIN` をダウンロードし、microSD 直下の `RETROGO.BIN` を上書きするだけです（ROM・セーブデータ・設定はそのまま維持されます）。

<a id="optional-rgapps-setup-ja"></a>

#### オプション: RGApps セットアップ（PlayStation / EasyRPG）
PlayStation と EasyRPG は、任意のミニ Linux 実行環境（`RGApps`）経由で起動します。純正ファームウェア由来のファイルは再配布できないため、必要なファイルを microSD に置いて **TRIMUI MODEL S 実機上で自動セットアップ** します（PC 上の Docker やビルド環境は不要です）。

> **注意:** Linux アプリ実行中は、Retro-Go のオートレジューム・バックグラウンドステート保存・ゲーム内 `MENU` は適用されません。アプリを終了するとランチャーの元の選択位置へ戻ります。

1. microSD カードに **200 MB 以上の空き容量** があることを確認し、以下の **3 ファイル** を **ルート直下 (`/`)** にコピーします：
   - TRIMUI MODEL S 公式リカバリイメージ `V0.108`（例: `trimui_modelS_dark_V0.108.img`）
   - [MinUI-Legacy-Trimui-Model-S v1.7.6](https://github.com/shauninman/MinUI-Legacy-Trimui-Model-S/releases/tag/v1.7.6) の `MinUI-20210806-0.zip`
   - **[Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases)** の `rgapps-base.zip`
2. TRIMUI MODEL S で Retro-Go の TopMenu を開き、`MENU` → **`RGApps セットアップ`**（英語: `Setup RGApps`）→ **`開始する`** を選択します。
   *（ルート直下に 3 ファイルが揃っているときだけメニュー項目が表示されます。）*
3. 抽出と検証が完了するまで待ちます（*完了まで電源を切らないでください*）。正常完了すると、ルート直下に置いた **3 つの元ファイルは自動的に削除** されます。
4. ゲームや任意データを配置して起動します：
   - **PlayStation**: `/Roms/psx/`（または `/Roms/ps/`）にディスクイメージ、任意の BIOS は `/RGApps/psx/bios/`
   - **EasyRPG**: `/Roms/easyrpg/<ゲーム名>/`（`RPG_RT.ldb` を含むフォルダ）、共通 RTP は `/Roms/easyrpg/rtp/`

### microSD フォルダ構成

```text
/
├── RETROGO.BIN                 # ファームウェア本体
├── bios/
│   └── gba_bios.bin            # 任意: 実機 GBA BIOS
├── retro-go/
│   └── themes/<テーマ名>/      # 任意: Retro-Go 互換テーマ
└── Roms/
    ├── nes/  (または fc/)      # .nes
    ├── gb/                     # .gb
    ├── gbc/                    # .gbc
    ├── snes/ (または sfc/)     # .sfc, .smc
    ├── gba/                    # .gba
    ├── md/                     # .md, .gen, .smd
    ├── gg/                     # .gg
    ├── sms/                    # .sms
    ├── pce/                    # .pce
    ├── psx/  (または ps/)      # 任意 (RGApps): .cue, .iso, .pbp, .bin, .img
    ├── easyrpg/                # 任意 (RGApps): <ゲーム>/RPG_RT.ldb、rtp/
    └── music/                  # .mp3, .flac, .spc, .nsf/.m3u, .psf/.minipsf（サブフォルダ対応）
```

### 操作方法

- **起動**: 通常電源 ON で前回のゲームを自動再開 / `MENU` を押しながら電源 ON でランチャー起動
- **ランチャー**: 十字キー（移動）· `A`（決定 / 起動）· `B`（戻る）· `SELECT`（再読み込み）· `X`（ボタン・LCD テスト）· `MENU`（共通設定）
- **ゲーム中**:
  - `MENU` — ゲーム内メニューを開く（同時にバックグラウンドでステート保存）
  - **GBA**: `X` / `Y` = A / B 連射
  - **メガドライブ（6 ボタン）**: `Y`=A、`B`=B、`A`=C、`L`=X、`X`=Y、`R`=Z、`START`=START、`SELECT`=MODE
- **音楽プレイヤー**:
  - `L` / `R` — 音量調整（USB DAC と内蔵スピーカーで個別に記憶）
  - コントロールパネル — 前へ / 再生・一時停止 / 次へ / リピート切替 / 画面消灯 / 終了
  - 画面消灯中は誤操作防止のため `MENU` のみで復帰します。USB-C DAC を抜くと自動で一時停止します。

---

<a id="building-from-source"></a>

## Building from Source / ビルド方法

<details>
<summary>For developers / 開発者向け手順</summary>

Requires Ubuntu / WSL with `git`, `make`, `gcc`, `python3`, `liblz4-1`, `gcc-arm-none-eabi`, `g++-arm-none-eabi`, and `libnewlib-arm-none-eabi`. External dependencies are fetched automatically into `.deps/`.

```sh
# Build microSD boot binary (RETROGO.BIN) and flashable image (retro-go-model-s.img.zip)
sh ./build-sd-boot.sh
# Output: build/sd-boot/RETROGO.BIN, build/sd-boot/retro-go-model-s.img.zip

# Package open-source RGApps base archive (after building linux-apps/)
sh ./linux-apps/pack-base.sh
# Output: build/sd-boot/rgapps-base.zip
```

</details>

---

<a id="license--credits"></a>

## License & Credits / ライセンス・謝辞

Licensed under **GNU General Public License v2.0 ([LICENSE](LICENSE))**.  
Prebuilt release binaries statically link `libretro/snes9x2005` and `libretro/Genesis-Plus-GX`, which include non-commercial license clauses — release binaries are strictly for **personal, non-commercial use**.

本プロジェクトは **GNU General Public License v2.0 ([LICENSE](LICENSE))** の下で公開されています。配布バイナリには非商用条項を含む `libretro/snes9x2005` および `libretro/Genesis-Plus-GX` が静的リンクされているため、リリースバイナリは**個人・非商用利用の範囲**でご利用ください。

Built with:
- [Retro-Go](https://github.com/ducalex/retro-go) (Nofrendo / Gnuboy / PCE-GO / Theme spec)
- [libretro/snes9x2005](https://github.com/libretro/snes9x2005) · [libretro/gpsp](https://github.com/libretro/gpsp) · [libretro/Genesis-Plus-GX](https://github.com/libretro/Genesis-Plus-GX)
- [TinyUSB](https://github.com/hathach/tinyusb) · [allwinner_driver](https://github.com/hathach/allwinner_driver) · [FatFs](https://github.com/abbrev/fatfs) · [emu2149](https://github.com/digital-sound-antiques/emu2149)
- [dr_libs (`dr_flac`)](https://github.com/mackron/dr_libs) · [minimp3](https://github.com/lieff/minimp3) · [nezplay (NEZplug)](https://github.com/BouKiCHi/nezplay) · [sexyPSF](https://github.com/CoreDumpling/sexypsf) · [miniz](https://github.com/richgel999/miniz)
- [XBoot TRIMUI board support](https://github.com/xboot/xboot/tree/main/src/arch/arm32/mach-trimui) · [JFドットK12x10](http://jikasei.me/font/jf-dotfont/)
