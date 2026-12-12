# Retro-Go for TRIMUI MODEL S

TRIMUI MODEL S（Allwinner F1C200S / ARM926EJ-S / 64 MB DDR1 / 320×240 RGB LCD）向けのベアメタル Retro-Go 移植版です。
Linux を介さず microSD から直接起動することで、電源投入から約 0.75 秒でランチャー／ゲーム再開に到達します。

## 主な特徴

- **対応プラットフォーム・コア**
  | 拡張子 | プラットフォーム | コア | 備考 |
  | --- | --- | --- | --- |
  | `.nes` | NES / Famicom | Retro-Go Nofrendo | Mapper 69 + `emu2149` (Sunsoft 5B) 対応 |
  | `.gb`、`.gbc` | Game Boy / Color | Retro-Go Gnuboy | `.srm` バッテリーセーブ対応 |
  | `.sfc`、`.smc` | Super NES / SFC | `libretro/snes9x2005` | Blargg APU（ゲーム別 `Fast 16k` / `Accurate 16k` / `Accurate 32k` 切替対応）・SA-1 / SPC7110 / SuperFX / S-DD1 / DSP1-4 / C4 / S-RTC・HiROMデインターリーブ対応 |
  | `.gba` | Game Boy Advance | `libretro/gpsp` | ARMv5TE (ARM926EJ-S) dynarec 有効、最大 32 MB ROM 全量 RAM 展開、内蔵オープンソース BIOS（外部 `gba_bios.bin` 自動優先） |
  | `.gg`、`.sms` | Game Gear / Master System | `libretro/Genesis-Plus-GX` | 160×144 / 256×192 ネイティブ RGB565、YM2413 FM 音源、`.srm` バッテリーセーブ対応 |
  | `.md`、`.gen`、`.smd` | Mega Drive / Genesis | `libretro/Genesis-Plus-GX` | 6 ボタンパッド、YM2612 + PSG（モノラル Blip Buffer）、`.srm` バッテリーセーブ対応 |

- **高速化・64 MB RAM 活用**
  - CPU 720 MHz 駆動、64 MB MMU マッピング + 48 MB ヒープ。
  - DEBE ネイティブ RGB565 出力、乗算レス高速スケーラー、動的フレームスキップにより多くのタイトルで 60 fps 動作。
  - SPL ローダー＋アプリ双方で 24 MHz / 4-bit バス / CMD18 マルチブロック読込に対応（実機計測: ローダー約 312 ms + メニュー準備約 443 ms）。

- **非同期 MENU セーブ & 自動再開**
  - ゲーム中に `MENU` を開くとバックグラウンドで非同期ステート保存を開始し、画面左下に `SAVING...` → `OK` と表示します。保存中もそのままメニュー操作が可能です。
  - 各 ROM 専用の `.sta` 保存に加え、microSD ルートの `RGRES0.BIN` / `RGRES1.BIN` のデュアルスロットで破損対策を行っています。
  - 通常電源投入時は前回のゲームを自動再開し、`MENU` を押しながら電源を入れるとランチャーを開きます。
  - NES / GB・GBC / SNES / GBA のすべてで `.srm` バッテリーセーブの読み書きに対応します。

- **UI・フォント・機種別設定**
  - 等倍表示のゲーム内メニューと、`JF-Dot-k12x10` ベースの日本語・英字ビットマップフォントを採用。
  - スケーリング設定（`Auto` / `Native` / `Fit` / `Full` / `Integer` / `Aspect`）およびフィルタ（`Nearest` / `Horizontal` / `Bilinear` 縦横補間）をプラットフォームごとに個別保存します（`0:/RGUIPREF.BIN`）。
  - ランチャーに戻ったときや起動時に、最後に選択・プレイしていたフォルダとゲームにカーソルを自動復元します。
  - SNES ゲーム中は `Options → SNES Sound` で `Fast 16k` / `Accurate 16k` / `Accurate 32k` を切り替えられ、ROM ごとに自動保存されます（`0:/RGSNDSP.BIN`）。
  - `Aspect` モードでは縦方向を伸ばさず 4:3 アスペクト比（偶数幅丸め、SNES は 300×224）で表示します。

## ビルド方法

1. Ubuntu / WSL に `git`、`make`、`gcc-arm-none-eabi`、`g++-arm-none-eabi`、`libnewlib-arm-none-eabi` を用意します。
2. リポジトリのルートで以下を実行します：
   - RAM 起動用バイナリのみビルド:
     ```sh
     wsl -- sh ./build-probe.sh
     ```
     出力: `build/model-s-probe.bin`, `build/model-s-probe.elf`
   - microSD 直接ブート用 SPL + ペイロードをビルド:
     ```sh
     wsl -- sh ./build-sd-boot.sh
     ```
     出力: `build/sd-boot/model-s-spl.bin`, `build/sd-boot/RETROGO.BIN`

必要な外部依存（TinyUSB、Allwinner ドライバ、FatFs、Retro-Go、emu2149、snes9x2005、gpSP）は固定コミットで `.deps/` 以下へ自動取得されます。

## RAM 起動（FEL モード）

1. [XFEL v1.4.0](https://github.com/xboot/xfel/releases/tag/v1.4.0) の Windows 版を展開し、`.deps/xfel/xfel-windows-v1.4.0/xfel.exe` へ配置（または `-Xfel` でパス指定）します。
2. USB 接続し、MODEL S の電源 OFF・microSD を抜いた状態で **L + R を押しながら電源 ON** にします（USB ID `1F3A:EFE8`、初回は WinUSB ドライバを割り当て）。
3. PowerShell から実行します：
   ```powershell
   ./run-probe.ps1 -MenuStatus
   ```
   本体の **L + R + MENU**、または `./run-probe.ps1 -ConnectOnly -ReturnToFel` でいつでも FEL モードへ復帰できます。

## microSD からの直接起動（初回セットアップ）

### 方法 A: リリースイメージを書き込む（推奨・最も簡単）

1. [Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases) から `retro-go-model-s.img.zip` をダウンロードします（または `wsl -- sh ./build-sd-boot.sh` で `build/sd-boot/retro-go-model-s.img.zip` を生成）。
2. **Rufus** / **balenaEtcher** / **Raspberry Pi Imager** / `dd` などで microSD カードへ書き込みます（Rufus は `.img.zip` をそのまま指定可能）。
3. microSD を TRIMUI MODEL S に挿して電源を入れます。初回起動時に自動で microSD 全容量へ FAT32 パーティション拡張・フォーマット・`RETROGO.BIN` 復元・`/Roms` フォルダ作成が行われ、数秒でランチャーが起動します。
4. 起動完了後、電源を切って PC で `/Roms/<機種>/` に ROM を配置する（またはランチャー画面のまま USB 転送する）だけで遊べます。

※ 本体の内蔵 SPI フラッシュ上の純正ファームウェアは一切変更しません。

### 方法 B: 既存の microSD をフォーマットせず導入する（Windows PowerShell）

1. `wsl -- sh ./build-sd-boot.sh` を実行して `build/sd-boot/model-s-spl.bin` と `build/sd-boot/RETROGO.BIN` を生成します。
2. microSD を PC に接続し、管理者 PowerShell で以下を実行します（ドライブ文字とディスクサイズは `Get-Disk` / `Get-Partition` で確認）：
   ```powershell
   ./install-sd-boot.ps1 -DriveLetter E -CardSize <カードのバイト数>
   ```
   書き込み前に既存のブート領域を `build/sd-boot/boot-area-before-*.bin` へ退避し、8 KiB 位置へ SPL、FAT ルートへ `RETROGO.BIN` を配置します。

### 2回目以降の更新

SPL（`model-s-spl.bin`）は最大 8 MiB のペイロードに対応しているため、**通常のアップデートは microSD ルートの `RETROGO.BIN` を上書きするだけ**で完了します（セーブデータや ROM・設定ファイルはそのまま維持されます）。

- **方法 1（PC でコピー）**: [Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases) から最新の `RETROGO.BIN` をダウンロードし、microSD カード直下の `RETROGO.BIN` を上書きします。
- **方法 2（USB 転送）**: ランチャー画面で PC と USB 接続し、PowerShell から `RETROGO.BIN` や ROM ファイルを microSD へ直接転送できます（CRC-32 検証付き）：

```powershell
./send-usb-file.ps1 -Path '.\build\sd-boot\RETROGO.BIN' -Destination '/RETROGO.BIN'
./send-usb-file.ps1 -Path '.\Example.gba' -Destination '/Roms/gba/Example.gba'
```

## ディレクトリ構成（microSD）

- `/RETROGO.BIN` — アプリ本体
- `/Roms/nes/` (または `fc`) — NES ROM (`.nes`)
- `/Roms/gb/`, `/Roms/gbc/` — GB / GBC ROM (`.gb`, `.gbc`)
- `/Roms/snes/` (または `sfc`) — SNES ROM (`.sfc`, `.smc`)
- `/Roms/gba/` — GBA ROM (`.gba`)
- `/Roms/gg/`, `/Roms/sms/` — Game Gear / Master System ROM (`.gg`, `.sms`)
- `/Roms/md/` — Mega Drive / Genesis ROM (`.md`, `.gen`, `.smd`)
- `/bios/gba_bios.bin` (任意) — 実機 GBA BIOS（未配置時は内蔵のオープンソース BIOS を自動使用）
- `/retro-go/themes/<テーマ名>/` (任意) — [Retro-Go 互換テーマ](https://github.com/ducalex/retro-go/blob/master/THEMING.md)

## 操作方法

- **ランチャー**: 十字キー（選択）、A（決定）、B（親フォルダ）、SELECT（再読み込み）、X（ボタン・LCDテスト画面）、MENU（共通設定）
- **ゲーム中**:
  - `MENU` — ゲーム内メニューを開く（開くと同時に非同期セーブ開始）
  - GBA の `X` / `Y` — Turbo A / Turbo B
  - Mega Drive の 6 ボタン配置 — `Y=A`、`B=B`、`A=C`、`L=X`、`X=Y`、`R=Z`、`START=START`、`SELECT=MODE`
  - `L + R + MENU` — FEL モードへ復帰

## ライセンス・謝辞

本プロジェクトは **GNU General Public License v2.0 ([LICENSE](LICENSE))** の下で公開されています（静的リンクする `Retro-Go` / `Nofrendo` / `Gnuboy` / `gpSP` の GPL-2.0 に準拠）。

なお、ビルド時に組み込まれる `libretro/snes9x2005` および `libretro/Genesis-Plus-GX` には **非商用ライセンス条項** が含まれます。配布バイナリ（リリースアセット）は個人・非商用利用の範囲でご利用ください。

本プロジェクトは以下のオープンソースプロジェクトの成果物を利用しています：
- [Retro-Go](https://github.com/ducalex/retro-go) (Nofrendo / Gnuboy / UI テーマ仕様 — GPL-2.0)
- [libretro/snes9x2005](https://github.com/libretro/snes9x2005) (Snes9x Non-Commercial / GPL-2.0 / MIT)
- [libretro/gpsp](https://github.com/libretro/gpsp) (内蔵 Open GBA BIOS 含む — GPL-2.0)
- [libretro/Genesis-Plus-GX](https://github.com/libretro/Genesis-Plus-GX) (Non-Commercial / GPL-2.0)
- [TinyUSB](https://github.com/hathach/tinyusb) (MIT) & [allwinner_driver](https://github.com/hathach/allwinner_driver)
- [FatFs](https://github.com/abbrev/fatfs) (FatFs License) & [emu2149](https://github.com/digital-sound-antiques/emu2149) (MIT)
- [XBoot TRIMUI ボード設定](https://github.com/xboot/xboot/tree/main/src/arch/arm32/mach-trimui) (MIT)
- [JFドットK12x10](http://jikasei.me/font/jf-dotfont/)
