# Retro-Go for TRIMUI MODEL S

TRIMUI MODEL S（Allwinner F1C200S / ARM926EJ-S / 64 MB DDR1 / 320×240 RGB LCD）向けのベアメタル Retro-Go 移植版です。
microSD から直接起動し、保存状態に応じてゲームを再開するかランチャーを表示します。

> **English:** Bare-metal port of Retro-Go for the **TRIMUI MODEL S** (Allwinner F1C200S / ARM926EJ-S / 64 MB DDR1 / 320×240 RGB LCD). Boots directly from microSD in under a second without Linux, auto-resuming your last game or opening the launcher. Internal SPI flash (stock firmware) is never modified.  
> Jump to: [Installation](#installation) · [ROM Folders](#directory-layout) · [Controls](#controls) · [License](#license)

## 主な特徴 / Key Features

- **対応プラットフォーム・コア / Supported Systems & Cores**
  | 拡張子 / Ext | プラットフォーム / System | コア / Core | 備考 / Notes |
  | --- | --- | --- | --- |
  | `.nes` | NES / Famicom | Retro-Go Nofrendo | Mapper 69 + `emu2149` (Sunsoft 5B) 対応 |
  | `.gb`, `.gbc` | Game Boy / Color | Retro-Go Gnuboy | `.srm` バッテリーセーブ対応 (SRAM save) |
  | `.sfc`, `.smc` | Super NES / SFC | `libretro/snes9x2005` | Blargg APU（ゲーム別 `Fast 16k` / `Accurate 16k` / `Accurate 32k` 切替対応）・SA-1 / SPC7110 / SuperFX / S-DD1 / DSP1-4 / C4 / S-RTC・HiROMデインターリーブ対応 |
  | `.gba` | Game Boy Advance | `libretro/gpsp` | ARMv5TE (ARM926EJ-S) dynarec 有効、最大 32 MB ROM 全量 RAM 展開、内蔵オープンソース BIOS（外部 `gba_bios.bin` 自動優先） |
  | `.gg`, `.sms` | Game Gear / Master System | `libretro/Genesis-Plus-GX` | 160×144 / 256×192 ネイティブ RGB565、YM2413 FM 音源、`.srm` バッテリーセーブ対応 |
  | `.md`, `.gen`, `.smd` | Mega Drive / Genesis | `libretro/Genesis-Plus-GX` | 6 ボタンパッド、YM2612 + PSG（モノラル Blip Buffer）、`.srm` バッテリーセーブ対応 |
  | `.pce` | PC Engine / TurboGrafx-16 | Retro-Go PCE-GO | HuCard、MENU 保存・復帰。CD-ROM² は対象外 (HuCard only) |
  | `.mp3`, `.flac`, `.spc` | 音楽プレイヤー / Music Player | Built-in (`minimp3` / `dr_flac` / Blargg SPC700) | USB-C DAC（UAC 1.0 / 2.0）自動切替、48 kHz ステレオ出力、リアルタイムレベルメータ、画面消灯（`MENU` で復帰） / Auto USB-C DAC switching, 48 kHz stereo, visualizer, screen-off mode |

- **高速化・64 MB RAM 活用**
  - CPU 720 MHz 駆動、64 MB MMU マッピング + 48 MB ヒープ。
  - DEBE ネイティブ RGB565 出力、乗算レス高速スケーラー、動的フレームスキップにより多くのタイトルで 60 fps 動作。
  - SNES は音声バッファの残量を毎フレーム確認し、余裕が少ないときに描画だけを省きます。入力と音声の処理は継続します。
  - SPL ローダーとアプリの両方が 24 MHz / 4-bit バス / CMD18 マルチブロック読込に対応。液晶の起動待ち 120 ms の間に microSD の読み込みを進めます。自動復帰時はランチャーを開くまで ROM 一覧と一覧用のテーマ画像を読み込みません。
  - USB 接続中に `./run-probe.ps1 -ConnectOnly -BootInfo -ResumeStatus` で起動時間を確認できます。`loader_ms` は SD ローダーの処理時間（RAM 起動時は 0）、`menu_ms` はアプリ側の初期化から一覧準備またはゲーム復帰完了までの時間です。電源投入直後の Boot ROM 処理や液晶への初回表示待ちは含みません。

- **非同期 MENU セーブ & 自動再開**
  - ゲーム中に `MENU` を開くとバックグラウンドで非同期ステート保存を開始し、画面左下に `SAVING...` → `OK` と表示します。保存中もそのままメニュー操作が可能です。
  - 各 ROM 専用の `.sta` 保存に加え、microSD ルートの `RGRES0.BIN` / `RGRES1.BIN` のデュアルスロットで破損対策を行っています。
  - 通常電源投入時は前回のゲームを自動再開し、`MENU` を押しながら電源を入れるとランチャーを開きます。
  - NES / GB・GBC / SNES / GBA のすべてで `.srm` バッテリーセーブの読み書きに対応します。

- **UI・フォント・機種別設定**
  - TOPMENU、ROM 一覧、ゲーム内 MENU の電池アイコンは、MODEL S の LRADC 値を平均した5段階の目安です。USB 給電中は変動します。灰色の線は未取得、赤は残量低下を示します。
  - 等倍表示のゲーム内メニューと、`JF-Dot-k12x10` ベースの日本語・英字ビットマップフォントを採用。
  - スケーリング設定（`Auto` / `Native` / `Fit` / `Full` / `Integer` / `Aspect`）およびフィルタ（`Nearest` / `Horizontal` / `Bilinear` 縦横補間）をプラットフォームごとに個別保存します（`0:/RGUIPREF.BIN`）。
  - ランチャーに戻ったときや起動時に、最後に選択・プレイしていたフォルダとゲームにカーソルを自動復元します。
  - SNES ゲーム中は `Options → SNES Sound` で `Fast 16k` / `Accurate 16k` / `Accurate 32k` を切り替えられ、ROM ごとに自動保存されます（`0:/RGSNDSP.BIN`）。
  - NTSC版NES・ファミコンの `Full` は256×240全体を320×240に拡大します。`Fit` は上下8行ずつを切り、中央の256×224を全画面に拡大します。`Aspect` は全240行を保ち、画素比8:7に近い292×240で左右に14ドットずつ黒帯を入れます。
  - その他の機種の `Aspect` は縦方向を伸ばさず 4:3 アスペクト比（偶数幅丸め、SNES は 300×224）で表示します。

## ビルド方法

1. Ubuntu / WSL に `git`、`make`、`gcc-arm-none-eabi`、`g++-arm-none-eabi`、`libnewlib-arm-none-eabi` を用意します。microSD の標準ビルドではホスト側の `gcc`、`python3`、`liblz4-1` も使います。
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

     標準の `RETROGO.BIN` は LZ4 自己展開形式です。既存の SPL のまま更新でき、ROM やセーブの形式は変わりません。`loader_ms` は展開用のデータ移動と展開時間を含みます。比較用の非圧縮版は `wsl -- env LZ4=0 sh ./build-sd-boot.sh` で生成できます。どちらのビルドも同じ出力先を使います。

     圧縮版を FEL で試す場合は、標準の microSD ビルド直後に `./run-probe.ps1 -Packed -MenuStatus` を実行します。通常の RAM 起動用ファイルは非圧縮のままです。

### 起動時間の比較

同じ MODEL S と microSD で、同一アプリを MENU を押しながら起動した実測例です。各 1 回の測定で、カードやファイル配置によって変動します。

| 形式 | RETROGO.BIN | ローダー（展開含む） | 一覧準備 | 合計 |
|---|---:|---:|---:|---:|
| 非圧縮 | 3,369,148 B | 1,168 ms | 166 ms | 1,334 ms |
| LZ4 | 1,294,412 B | 597 ms | 166 ms | 763 ms |

必要な外部依存（TinyUSB、Allwinner ドライバ、FatFs、Retro-Go、emu2149、snes9x2005、gpSP、dr_libs）は固定コミットで `.deps/` 以下へ自動取得されます。

## RAM 起動（FEL モード）

1. [XFEL v1.4.0](https://github.com/xboot/xfel/releases/tag/v1.4.0) の Windows 版を展開し、`.deps/xfel/xfel-windows-v1.4.0/xfel.exe` へ配置（または `-Xfel` でパス指定）します。
2. USB 接続し、MODEL S の電源 OFF・microSD を抜いた状態で **L + R を押しながら電源 ON** にします（USB ID `1F3A:EFE8`、初回は WinUSB ドライバを割り当て）。
3. PowerShell から実行します：
   ```powershell
   ./run-probe.ps1 -MenuStatus
   ```
   本体の **L + R + MENU**、または `./run-probe.ps1 -ConnectOnly -ReturnToFel` でいつでも FEL モードへ復帰できます。

<a id="installation"></a>

## microSD からの直接起動（初回セットアップ） / Installation (microSD)

### 方法 A: リリースイメージを書き込む（推奨・最も簡単） / Method A: Flash the Release Image (Recommended)

**日本語:**
1. [Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases) から `retro-go-model-s.img.zip` をダウンロードします（または `wsl -- sh ./build-sd-boot.sh` で `build/sd-boot/retro-go-model-s.img.zip` を生成）。
2. **Rufus** / **balenaEtcher** / **Raspberry Pi Imager** / `dd` などで microSD カードへ書き込みます（Rufus は `.img.zip` をそのまま指定可能）。**書き込み先のカードの内容は消去されます。**
3. microSD を TRIMUI MODEL S に挿して電源を入れます。初回起動時に自動で microSD 全容量へ FAT32 パーティション拡張・フォーマット・`RETROGO.BIN` 復元・`/Roms` フォルダ作成が行われ、数秒でランチャーが起動します。
4. 起動完了後、電源を切って PC で `/Roms/<機種>/` に ROM を配置する（またはランチャー画面のまま USB 転送する）だけで遊べます。

※ 本体の内蔵 SPI フラッシュ上の純正ファームウェアは一切変更しません。

**English:**
1. Download `retro-go-model-s.img.zip` from [Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases) (or build it yourself with `wsl -- sh ./build-sd-boot.sh`).
2. Flash the image to a spare microSD card using **Rufus**, **balenaEtcher**, **Raspberry Pi Imager**, or `dd` (Rufus accepts `.img.zip` directly). **All existing data on the target card will be erased.**
3. Insert the microSD card into your TRIMUI MODEL S and power it on. On first boot, it automatically expands and formats the FAT32 partition to fill the card, restores `RETROGO.BIN`, creates the `/Roms/` directories, and boots into the launcher in a few seconds.
4. Power off, copy your ROMs/music files into `/Roms/<system>/` on a PC (or transfer them over USB from the launcher), and you're ready to play.

*Note: This never touches or modifies the stock firmware in the internal SPI flash.*

### 方法 B: 既存の microSD をフォーマットせず導入する（Windows PowerShell） / Method B: Install on an Existing Card without Formatting (Windows)

1. `wsl -- sh ./build-sd-boot.sh` を実行して `build/sd-boot/model-s-spl.bin` と `build/sd-boot/RETROGO.BIN` を生成します。
2. microSD を PC に接続し、管理者 PowerShell で以下を実行します（ドライブ文字とディスクサイズは `Get-Disk` / `Get-Partition` で確認）：
   ```powershell
   ./install-sd-boot.ps1 -DriveLetter E -CardSize <カードのバイト数>
   ```
   書き込み前に既存のブート領域を `build/sd-boot/boot-area-before-*.bin` へ退避し、8 KiB 位置へ SPL、FAT ルートへ `RETROGO.BIN` を配置します。  
   *(English: Run `wsl -- sh ./build-sd-boot.sh`, then run the PowerShell command above as Administrator with your card's drive letter and byte size from `Get-Disk`. It backs up the existing boot sector, writes the SPL at 8 KiB, and copies `RETROGO.BIN` to the FAT root.)*

### 2回目以降の更新 / Updating

SPL（`model-s-spl.bin`）は最大 8 MiB のペイロードに対応しているため、**通常のアップデートは microSD ルートの `RETROGO.BIN` を上書きするだけ**で完了します（セーブデータや ROM・設定ファイルはそのまま維持されます）。  
*(English: To update an existing card, simply replace `/RETROGO.BIN` on the root of your microSD card. Your ROMs, saves, and settings are preserved.)*

- **方法 1（PC でコピー / Copy on PC）**: [Releases](https://github.com/mk-822/RetroGoForTrimuiModelS/releases) から最新の `RETROGO.BIN` をダウンロードし、microSD カード直下の `RETROGO.BIN` を上書きします（Download the latest `RETROGO.BIN` from Releases and overwrite `/RETROGO.BIN` on the microSD card）。
- **方法 2（USB 転送 / USB Transfer）**: ランチャー画面で PC と USB 接続し、PowerShell から `RETROGO.BIN` や ROM ファイルを microSD へ直接転送できます（CRC-32 検証付き / Connect via USB while in the launcher to push files with CRC-32 verification）：

```powershell
./send-usb-file.ps1 -Path '.\build\sd-boot\RETROGO.BIN' -Destination '/RETROGO.BIN'
./send-usb-file.ps1 -Path '.\Example.gba' -Destination '/Roms/gba/Example.gba'
```

### SNES・MD・GG・SMS のフレームレート計測

MD・GG・SMS では USB を外して遊べます。10 秒以上連続で遊んだ後、MENU → Quit で一覧に戻り、電源を切らずに USB を接続して次を実行します。

```powershell
./run-probe.ps1 -ConnectOnly -MdLast
```

本体は約 10 秒ごとに計測結果を RAM に保持します。`mdlast` は最後に完了した区間を返し、未計測なら `mdlast=waiting` を返します。MENU を開くと集計途中の区間を破棄します。次の MD・GG・SMS 起動または電源断で結果は消えます。

ゲーム中に USB 接続し、メニューを閉じた状態で実行します。`-SampleSeconds` に 1〜60 秒を指定できます。

```powershell
./run-probe.ps1 -ConnectOnly -GameStatus -SampleSeconds 10
```

`emulated` はゲームの処理回数、`drawn` は液晶への描画を要求した回数を、それぞれ秒あたりの平均で示します。`skipped` は計測中に描画を省いた回数、`missing_samples` は音声バッファが空になって無音で補ったサンプル数です。

USB シリアルで SNES は `snesperf`、MD・GG・SMS は `mdperf` を送信します。`core` は描画フレームのコア処理時間、`skip` は省略フレームのコア処理時間、`blit` は拡大と表示準備の時間です。いずれもゲーム起動からの累計で、16,000 カウントが 1 秒に相当します。`replaced` は表示待ちのフレームを次の描画で置き換えた累計回数、`q` は現在の音声バッファ残量（サンプル数）です。

`mdperf` の `audio` は audio_update からモノラル変換、音声バッファへの投入までの累計時間です。コア内部で行う音源処理は `core` または `skip` に含まれます。

`snesperf` の `signal` はモノラル変換後、音量調整前の PCM で振幅の絶対値が 10 を超えたサンプルの累計です。曲の切り替え前後で差分を取ると、バッファが空にならずに無音データが続く場合も検出できます。スピーカーから実際に音が出ているかは聴いて確認してください。

<a id="directory-layout"></a>

## ディレクトリ構成（microSD） / SD Card Directory Layout

- `/RETROGO.BIN` — アプリ本体 (Main firmware binary)
- `/Roms/nes/` (または / or `fc`) — NES / Famicom ROM (`.nes`)
- `/Roms/gb/`, `/Roms/gbc/` — GB / GBC ROM (`.gb`, `.gbc`)
- `/Roms/snes/` (または / or `sfc`) — SNES / SFC ROM (`.sfc`, `.smc`)
- `/Roms/gba/` — GBA ROM (`.gba`)
- `/Roms/gg/`, `/Roms/sms/` — Game Gear / Master System ROM (`.gg`, `.sms`)
- `/Roms/md/` — Mega Drive / Genesis ROM (`.md`, `.gen`, `.smd`)
- `/Roms/pce/` — PC Engine / TurboGrafx-16 HuCard (`.pce`)
- `/Roms/music/` — 音楽プレイヤー用ファイル / Music files (`.mp3`, `.flac`, `.spc`; subfolders supported)
- `/Roms/psx/` — PCSX ReARMed 用ディスクイメージ（実験機能・別途 Linux 起動ファイルが必要 / Experimental, requires separate Linux runtime）
- `/Roms/easyrpg/<ゲーム名>/` — `RPG_RT.ldb` を含むプロジェクト（共通 RTP は `/Roms/easyrpg/rtp/` / Experimental, requires separate Linux runtime）
- `/bios/gba_bios.bin` (任意 / optional) — 実機 GBA BIOS（未配置時は内蔵のオープンソース BIOS を自動使用 / Uses built-in open-source BIOS if absent）
- `/retro-go/themes/<テーマ名>/` (任意 / optional) — [Retro-Go 互換テーマ / Retro-Go compatible themes](https://github.com/ducalex/retro-go/blob/master/THEMING.md)

## TOPMENU からの Linux 起動（実験中）

通常の microSD 起動で、ランチャーから PSX のディスクまたは EasyRPG のゲームフォルダを A で選択します。同名の CUE と IMG があれば CUE を選びます。Retro-Go は選択したパスを `/RGApps/launch.txt` に記録し、SD 上の Linux カーネルへ制御を渡します。Linux アプリには Retro-Go の高速保存やゲーム内 MENU は適用されません。Linux に移る直前に機種、選択パス、画面内の行を `/RGNOAUTO.FLG` に保存します。再起動時はそのゲームを選択した一覧に戻ります。従来のゲームのセーブデータは保持され、次に通常のコアで保存が成功すると、この印が解除されます。

Linux の診断ログは Retro-Go の一覧に戻ってから USB シリアルで取得できます。各ファイルの末尾最大 64 KiB を読みます。

```powershell
./run-probe.ps1 -ConnectOnly -LinuxLog launch.txt,handoff.log,easy.log,psx.log
./run-probe.ps1 -ConnectOnly -LinuxLog kernel.log
```

`handoff.log` は直近のカーネル起動と init 到達、`easy.log` と `psx.log` は各アプリの直近の実行記録です。EasyRPG Player 0.8.1.1 の「ムービーの再生」命令は未実装です。

`RETROGO.BIN` には Linux 本体や実行環境は含まれません。`linux-apps/build.sh` は開発機の WSL、Docker、ARM 用 QEMU、dtc、debugfs を使うローカル生成手順です。入力は本体から取り出した非圧縮カーネル `build/stock-kernel.raw`、V0.108 の本体イメージと抽出済み `rootfs.ext`（`build/stock-factory/`）、[MODEL S 版 MinUI](https://github.com/shauninman/MinUI-Legacy-Trimui-Model-S/releases/tag/v1.7.6) の `.deps/MinUI-20210806-0.zip` です。純正ファーム由来のファイルはローカル試験用です。

1. 新しいカードは通常の Retro-Go を一度起動し、領域拡張が完了してから電源を切ります。既存のカードは `RETROGO.BIN` を更新してください。
2. 上記の入力を用意し、Docker が動作する WSL でリポジトリ直下から `sh linux-apps/build.sh` を実行してください。
3. `build/rg-card/` **の中身**をカード直下にコピーします。空のディレクトリや隠しディレクトリも必要です。既存の PS メモリーカードやセーブは事前にバックアップしてください。
4. ゲームと必要な RTP を上記のパスに配置して起動します。

<a id="controls"></a>

## 操作方法 / Controls

- **起動 / Boot**:
  - 通常電源 ON — 前回のゲームを自動再開（Power on normally to auto-resume the last game）
  - `MENU` を押しながら電源 ON — ランチャーを開く（Hold `MENU` while powering on to open the launcher）
- **ランチャー / Launcher**: 十字キー（選択 / Navigate）、`A`（決定 / Launch）、`B`（親フォルダ / Back）、`SELECT`（再読み込み / Refresh）、`X`（ボタン・LCD テスト画面 / Input & LCD test）、`MENU`（共通設定 / Global options）
- **ゲーム中 / In-Game**:
  - `MENU` — ゲーム内メニューを開く（開くと同時に非同期セーブ開始 / Open in-game menu & start async save state）
  - GBA の `X` / `Y` — Turbo A / Turbo B
  - Mega Drive / Genesis 6 ボタン配置 (6-button layout) — `Y=A`, `B=B`, `A=C`, `L=X`, `X=Y`, `R=Z`, `START=START`, `SELECT=MODE`
- **音楽プレイヤー / Music Player**:
  - 同フォルダの `.mp3` / `.flac` / `.spc` を左半分に一覧表示、右半分に曲情報・出力先（`USB DAC` / `SPEAKER`）・レベルメータ・6 ボタンコンパネ（前へ / 停止・再生 / 次へ / 順再生・全曲・1 曲ループ / 画面消灯 / 終了）を表示します。  
    *(Left pane lists tracks in the current folder; right pane shows track info, `USB DAC`/`SPEAKER` status, real-time level meter, and a 6-button control panel: Prev, Play/Pause, Next, Repeat mode, Screen Off, Exit.)*
  - USB-C DAC を挿抜すると出力先が自動で切り替わり、抜去時は一時停止します。音量（0〜100%、5% 刻み）は USB DAC と内蔵スピーカーで個別に保存され（`0:/RGMUSIC.BIN`）、ヘッダー音量フォーカス時の左右キーまたは `L` / `R` ボタンで調整できます。  
    *(Plugging/unplugging a USB-C DAC switches output automatically and pauses on unplug. Volume 0–100% in 5% steps is saved separately for USB DAC and speaker via `L`/`R` or the header volume focus.)*
  - 画面消灯中は誤操作防止のため `MENU` ボタンのみで復帰します。再生中に電源を切った場合も、最後に開いた曲の位置を記憶します。  
    *(In screen-off mode, only `MENU` wakes the display. The last opened track is remembered even if you power off during playback.)*
- **共通 / System**: `L + R + MENU` — FEL モードへ復帰（Reboot into FEL mode）

<a id="license"></a>

## ライセンス・謝辞 / License & Credits

本プロジェクトは **GNU General Public License v2.0 ([LICENSE](LICENSE))** の下で公開されています（静的リンクする `Retro-Go` / `Nofrendo` / `Gnuboy` / `gpSP` の GPL-2.0 に準拠）。

なお、ビルド時に組み込まれる `libretro/snes9x2005` および `libretro/Genesis-Plus-GX` には **非商用ライセンス条項** が含まれます。配布バイナリ（リリースアセット）は個人・非商用利用の範囲でご利用ください。

> **English:** Licensed under **GNU General Public License v2.0 ([LICENSE](LICENSE))**. Because prebuilt binaries statically link `libretro/snes9x2005` and `libretro/Genesis-Plus-GX` (which include non-commercial license clauses), release binaries are strictly for **personal, non-commercial use**.

本プロジェクトは以下のオープンソースプロジェクトの成果物を利用しています：
- [Retro-Go](https://github.com/ducalex/retro-go) (Nofrendo / Gnuboy / PCE-GO / UI テーマ仕様 — GPL-2.0)
- [libretro/snes9x2005](https://github.com/libretro/snes9x2005) (Snes9x Non-Commercial / GPL-2.0 / MIT)
- [libretro/gpsp](https://github.com/libretro/gpsp) (内蔵 Open GBA BIOS 含む — GPL-2.0)
- [libretro/Genesis-Plus-GX](https://github.com/libretro/Genesis-Plus-GX) (Non-Commercial / GPL-2.0)
- [TinyUSB](https://github.com/hathach/tinyusb) (MIT) & [allwinner_driver](https://github.com/hathach/allwinner_driver)
- [FatFs](https://github.com/abbrev/fatfs) (FatFs License) & [emu2149](https://github.com/digital-sound-antiques/emu2149) (MIT)
- [dr_libs (`dr_flac`)](https://github.com/mackron/dr_libs) (Public Domain / MIT-0) & [minimp3](https://github.com/lieff/minimp3) (CC0)
- [XBoot TRIMUI ボード設定](https://github.com/xboot/xboot/tree/main/src/arch/arm32/mach-trimui) (MIT)
- [JFドットK12x10](http://jikasei.me/font/jf-dotfont/)
