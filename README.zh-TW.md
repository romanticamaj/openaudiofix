<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>在自己的電腦上修復受損的錄音。</strong><br>
  重建爆音、修補跳音、整理人聲，還能對齊多支麥克風並混音。<br>
  每一筆修改都先聽過再決定要不要留。</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>聽範例</strong></a> ·
    <a href="#快速開始">快速開始</a> ·
    <a href="#voice-音訊外掛">Voice 外掛</a> ·
    <a href="#文件">文件</a> ·
    <a href="CHANGELOG.zh-TW.md">版本更新</a> ·
    <a href="README.md">English</a>
  </p>
  <p>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml/badge.svg"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/native.yml"><img alt="外掛建置" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/native.yml/badge.svg"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="已發布的應用程式版本" src="https://img.shields.io/github/v/release/romanticamaj/openaudiofix?color=8b7cf6&label=app"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="Voice 外掛 1.0.1" src="https://img.shields.io/badge/Voice%20%E5%A4%96%E6%8E%9B-1.0.1-8b7cf6"></a>
    <img alt="Python 3.10 至 3.12" src="https://img.shields.io/badge/python-3.10%E2%80%933.12-8b7cf6">
    <a href="LICENSE"><img alt="MIT 授權" src="https://img.shields.io/badge/license-MIT-8b7cf6"></a>
  </p>
</div>

![OpenAudioFix 繁中審聽工作區，波形與頻譜圖旁列出 11 筆修復，合併為 8 個試聽段](docs/screenshots/v050-studio-zh-TW.png)

## 為什麼用 OpenAudioFix

- **改了什麼都聽得到。** 在同一個播放位置切換原音、處理結果與差異音，也可以循環聽同一個字。
- **每一筆都能反悔。** 單筆保留原音、累積多筆決定後一次套用，或還原到先前的版本。
- **沒修的地方不會被動到。** 整數 PCM WAV 在零增益下做局部修復時，修復範圍以外的樣本維持原本的位元組。詳見[匯出時會改動哪些聲音](#匯出時會改動哪些聲音)。
- **錄音留在自己手上。** 瀏覽器只連到你電腦上的伺服器，不需雲端帳號，也不必上傳。
- **從修復到交付一次做完。** 八個修復模組、批次處理、多麥克風同步與混音、量過響度的交付副本、換回音軌的影片、命令列工具，以及 DAW 裡即時處理的外掛。
- **開放原始碼，測試公開。** 程式採 MIT 授權，v0.5.0 有 [768 項公開測試](docs/verification.zh-TW.md)。

## 先聽聽看

**[試聽 10 秒的真實錄音](https://romanticamaj.github.io/openaudiofix/)**。這段錄音有 228 處削波、3 處掉樣本，修復後 94.5% 的樣本維持原樣。不必安裝任何東西。

<img src="docs/assets/peaks.svg" alt="真實錄音的 18 毫秒片段，顯示修復前被切平的波峰與重建後的波形。">

## 從哪裡開始

| 手上的素材 | 用什麼 | 可以做什麼 |
|---|---|---|
| 一份錄音或影片 | 網頁版「新增專案」 | [逐筆審聽](#審聽與版本)，另存 WAV 或新的影片。 |
| 同一集節目，每人一支麥克風 | 「同一集的多軌錄音」 | [對齊後混音](#同步與混聽)，也能依各軌原長分別匯出。 |
| 多集節目或彼此無關的錄音 | 「獨立批次」 | [批次處理](#批次處理試修與交付)，只重試失敗檔案，先下載已完成的成果。 |
| DAW 裡的人聲音軌 | [OpenAudioFix Voice](#voice-音訊外掛) | [下載外掛](https://github.com/romanticamaj/openaudiofix/releases)（Windows 或 macOS）。可邊聽邊調整電流嗡聲、噴麥與齒音，也能直接在音軌上執行網頁版的修復，結果相同。 |
| 腳本或伺服器 | [`afix` 命令列](#命令列) | 不開瀏覽器也能掃描和修復檔案。 |

## 快速開始

需要 Python 3.10 至 3.12、Node.js 22 和 npm，並確認可直接執行 `ffmpeg` 和 `ffprobe`。

```bash
git clone https://github.com/romanticamaj/openaudiofix.git
cd openaudiofix
```

<details open>
<summary><strong>Windows（PowerShell）</strong></summary>

```powershell
python -m venv .venv
.venv/Scripts/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
$env:AFIX_WEB_DIST = (Resolve-Path web/dist).Path
.venv/Scripts/python -m server.launcher
```

</details>

<details>
<summary><strong>macOS 或 Linux</strong></summary>

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
AFIX_WEB_DIST="$PWD/web/dist" .venv/bin/python -m server.launcher
```

</details>

<details>
<summary><strong>Docker Compose（從這份原始碼建置）</strong></summary>

CPU 和 NVIDIA 版本共用 `openaudiofix-data` 資料卷，請擇一執行。使用 CPU 時執行以下指令。

```bash
docker compose up -d --build
```

如需使用 GPU 背景修復，請在主機安裝 NVIDIA 驅動程式和 NVIDIA Container Toolkit，再執行以下指令。

```bash
docker compose -f docker-compose.yml -f docker-compose.gpu.yml up -d --build
```

執行 `docker compose stop` 停止服務。升級時請保留資料卷。

</details>

<details>
<summary><strong>Windows 已有隔離 GPU 測試環境</strong></summary>

已安裝獨立 GPU 環境時，改用該環境的 Python 啟動。例如，採用[隔離 GPU 測試](docs/verification.zh-TW.md#隔離-gpu-實機檢查)的目錄配置，且模型已下載到下列快取時，可在新的 PowerShell 視窗執行以下指令。若 CPU 伺服器仍在同一連接埠運作，請先在原視窗以 Ctrl+C 結束。

```powershell
$env:AFIX_WEB_DIST = (Resolve-Path web/dist).Path
$env:AFIX_MODELS = (Resolve-Path .venv/ci-models).Path
$env:HF_HOME = (Resolve-Path .venv/hf-cache).Path
.venv/gpu/Scripts/python -m server.launcher
```

</details>

啟動後開啟 <http://127.0.0.1:8765/>。伺服器只接受本機連線。之後要再次啟動，只需執行設定 `AFIX_WEB_DIST` 並啟動伺服器的指令（PowerShell 是最後兩行）。按 **Ctrl+C** 停止。

**手邊沒有錄音？** 選「新增專案 → 用 10 秒範例試修」。程式會在本機合成雙聲道錄音，插入 32 處掉樣本，再用 CPU 修復。按 **1** 聽原始、**2** 聽處理後、**3** 聽差異音，最後按「匯出」。安靜處可能不需要修復，修復筆數可能少於 32。

> [!NOTE]
> `main` 是 0.5.0 加上[尚未發布](CHANGELOG.zh-TW.md#尚未發布)的變更。已發布的 [v0.2.0 Docker 映像](https://github.com/romanticamaj/openaudiofix/blob/v0.2.0/README.zh-TW.md#快速開始)還沒有歷史版本、獨立批次與混音，想用本頁介紹的功能請從原始碼建置。

<details>
<summary><strong>升級既有安裝</strong></summary>

<a id="升級方式"></a>

先停掉舊伺服器，備份「設定 → 儲存空間」所列的**整個工作資料夾**，包含 `afix.db`、原始錄音及修復成果。Docker 使用者請備份 `openaudiofix-data` 資料卷。以新版開啟原有資料，若需回到舊版，請先還原備份。曾在舊版清理過「只留人聲」的專案，請看[重新匯出說明](CHANGELOG.zh-TW.md#從-02x-升級)。

</details>

本機安裝需要 NVIDIA 降噪時，可從「模組與模型 → 背景修復」安裝套件及模型，約需 6 GB。工作資料夾、模型位置與主機名稱詳見[設定說明（英文）](docs/configuration.md)。

## 能修什麼

| 模組 | 修復內容 | 需要 |
|---|---|---|
| **削波修復** | 輸入音量過大被切平的峰值 | CPU |
| **Glitch 修復** | 錄音介面緩衝掉樣本造成的噠噠聲和跳音 | CPU |
| **電流嗡聲** | 穩定的 50 或 60 Hz 底噪與諧波 | CPU，手動啟用 |
| **嘴音** | 短促、孤立的嘴部雜音 | CPU，手動啟用 |
| **噴麥** | 語音附近的低頻氣流衝擊 | CPU，手動啟用 |
| **齒音** | 取樣率至少 12 kHz 的錄音中，持續且刺耳的高頻摩擦音 | CPU，手動啟用 |
| **背景修復** | 用 MossFormer2 降低雜音和空間聲 | NVIDIA GPU，選用 |
| **只留人聲** | 將偵測到的語音區間以外的聲音靜音，移除部分另存一軌 | CPU |

四個手動啟用的模組在掃描後仍預設關閉。展開「局部試修」，選取疑似嘴音、噴麥或齒音的位置，可自動填入附近範圍並啟用該模組。聽聽看子音是否自然，再調整強度。強度為 0 時保留原音。電流嗡聲自動模式會找穩定基頻及諧波，手動指定 50 或 60 Hz 可能影響持續的低音。

「只留人聲」首次使用時可能會下載 Silero 語音模型。與說話重疊的背景聲仍可能保留。若手邊有 WAV 或 FLAC，建議優先使用。[各模組的運作原理（英文）](docs/how-it-works.md)

## 審聽與版本

在修復紀錄切換到「優先試聽」，先聽各類問題的代表片段，並標記為「已聽」或「待確認」。語音空檔依長度排序，其他局部修復依改動的訊號能量排序。相鄰的多筆修復可能合併為一個試聽段。

| 快捷鍵 | 操作 |
|---|---|
| **空白鍵** | 播放或暫停。 |
| **1** / **2** / **3** | 在同一位置切換原始、處理後或差異音。 |
| **←** / **→** | 跳至上一段或下一段。 |
| **L** | 循環試聽目前片段，可選前後各 0.25 到 5 秒。 |
| **Shift+L** | 交替播放原始與處理後的聲音，再按一次停止循環。 |

- **這一筆保留原音**會把該步的指定聲道和範圍換回此步輸入，後續步驟仍會運算。
- **累積多筆決定**後一次套用。修復流程只重跑一次，只建立一個新版本。
- **用未壓縮音訊比對循環區段。** 原音、結果與差異音共用同一個增益，切換時位置不會跑掉。
- **歷史版本**可試聽、下載浮點 WAV 或還原，還原後可再次匯出完整檔案。清理中間檔只作用於目前版本，若需回收舊版空間，請在歷史版本中刪除。

<table>
  <tr>
    <th>窄螢幕審聽</th>
    <th>分開下載交付音檔、差異音和修復紀錄</th>
  </tr>
  <tr>
    <td width="32%"><img src="docs/screenshots/v050-mobile-zh-TW.png" alt="窄螢幕的播放控制與差異音增益提示"></td>
    <td><img src="docs/screenshots/v050-export-zh-TW.png" alt="匯出視窗顯示格式、增益、寫檔結果及各類下載連結"></td>
  </tr>
</table>

## 批次處理、試修與交付

- 使用**獨立批次**處理多集節目時，可只處理新加入的檔案、重試失敗項目，或先打包已完成的成果。ZIP 的 `batch-summary.json` 列出每個檔案的狀態、設定與錯誤。多支麥克風錄同一集時，沿用預設的多軌專案。
- **修復預設**可儲存已勾選的模組和參數。匯出 JSON 後，可在另一台電腦匯入，或在命令列使用。匯入時遇到同名預設，可改名後「另存副本」，也可以取消。舊預設會保留，按「套用」才會修改目前的音軌設定。預設不含錄音和模型，所需模組須另行安裝。
- 開始修復前或重新選擇模組時，可在**局部試修**輸入起訖秒數，最長 30 秒。系統會依需求分析全檔的削波門檻、跳音格點及噪音底，再取前後最多各 3 秒處理。只播放選取範圍，原音與結果共用試聽增益。只保留最後一次試修。邊界、模型及前序步驟可能讓完整修復略有不同。
- **響度分析與發佈副本**可比較原音與修復母檔。指定目標響度和真峰值上限，另存 24-bit WAV。固定增益會先遵守峰值上限，可能比目標安靜。輸出後會重測。靜音或不足 400 毫秒的片段無法指定響度。
- 匯入 **MP4 或 MOV** 時先選音軌。完成後可將該軌以 AAC 編碼換回，另存新影片。其他音軌、影像和字幕沿用原串流。若容器、編碼或時間軸無法保留，請另用 WAV。

## 同步與混聽

同一集的分軌掃描完畢後，在多軌專案展開「同步與混聽」。按「檢查同步」後，程式以第一軌為基準，在前後各 30 秒內比對共同聲音。核對位移與極性後再按「套用估算值」。一次拍手可以推估起點，時鐘漂移需要多個不同時刻的比對結果。沒有足夠證據的音軌會保留手動設定。

![主持人與來賓的兩條波形，顯示 10 個吻合點、位移與漂移估計值，以及混音試聽控制](docs/screenshots/v050-mix-zh-TW.png)

1. **選來源。** 選原始分軌，或修復完成後選修復後分軌。每支麥克風也可以各自指定，不需要修的音軌可以直接加入修復後的混音。位移為正會延後起點，漂移為正會拉長音軌。
2. **試聽。** 拖曳共同播放頭，選取最多 30 秒，按「試聽混音」。可改音量、獨聽、靜音或反轉極性。若某支麥克風收到另一支較小聲的副本，可按「試用 9 dB」，先試聽兩人同時說話的段落，再決定要不要加強抑制。按「儲存設定」留給下次使用。
3. **匯出。** 匯出前會先顯示成品大小與所需空間。「匯出混音與分軌」會做 48 kHz 立體聲混音（24-bit WAV，樣本峰值上限 −1 dBFS）、對齊的浮點分軌和 JSON 紀錄。「只要混音」則只寫出同一份混音的單一 WAV。分軌包含極性與串音處理，保留調整音量、獨聽和靜音前的聲音。
4. **確認音量。** 混音完成後會顯示整體響度、真峰值與樣本峰值，可指定響度與上限另存交付副本。達不到目標時，畫面會說明是哪一種峰值限制了它。
5. **交給 DAW。** 用修復後分軌做的混音可以另行下載[修復標記 CSV](docs/daw-markers.zh-TW.md)，標記會換算到同一條 48 kHz 時間軸，包含每筆修復、保留原音的決定、軌名、是否送到混音和審聽狀態。各 DAW 接受的時間格式可能不同，請先校對一個已知位置。

開始新一次混音匯出時，舊成果只會保留上一次成功的混音。請在再次匯出、更換修復版本或刪除輸入前，先下載要保留的成果。若輸入版本已變更，必須還原原版本或重新混音才能下載對應成果。

## Voice 音訊外掛

**OpenAudioFix Voice** 是放在單聲道或立體聲人聲軌上的外掛，支援 Windows 與 macOS。完全在 DAW 內執行，不必開伺服器、網路、顯示卡或 Python。

![OpenAudioFix Voice 完整模式，已有一段修復結果](docs/screenshots/voice-full-zh-TW.png)

- **即時模式**：邊播放邊減輕電流嗡聲、噴麥和齒音，不增加延遲。
- **完整模式**：直接在音軌上執行網頁版的修復，包含削波修復、Glitch 修復、電流嗡聲、嘴音、噴麥、背景修復、齒音和只保留人聲。把段落擷取一次，之後播放就是修復後的聲音。結果與網頁版相同，每次修改都由[一致性檢查](native/README.zh-TW.md#一致性檢查)把關。

- **[下載 Voice 1.0.1](https://github.com/romanticamaj/openaudiofix/releases)**：Windows x64 提供 VST3，macOS 11 以上提供通用的 VST3 與 Audio Unit。可用安裝程式（`Setup.exe` 或 `.pkg`），或下載 ZIP，裡面是外掛與預設、原始碼、授權文件。[安裝方式與兩種模式](native/README.zh-TW.md)
- 即時模式可用 A／B 比較兩組設定、聽差異音，並自動化控制項。介面可縮放，支援繁體中文與英文。
- 網頁版、命令列和外掛可以交換[共用修復預設](native/presets/)。外掛的背景修復以處理器運算，不需要顯示卡，需要 [228 MB 的模型檔](native/README.zh-TW.md#背景修復的模型檔)，安裝程式會一併安裝，外掛也能自行下載。
- Linux 可用 CMake 從原始碼建置供測試。[建置說明](native/README.zh-TW.md#從儲存庫根目錄建置)

使用網頁版、Python 或 Docker 不必編譯 JUCE。外掛有獨立的版本與測試。

## 命令列

本機安裝已包含 `afix`。若只用命令列，請確認能執行 `ffmpeg` 和 `ffprobe`，再於啟用的 Python 虛擬環境中執行 `python -m pip install -e .`。以下 PowerShell 範例可直接使用前面建立的虛擬環境。

```powershell
.venv/Scripts/python -m openaudiofix scan docs/demo/before.mp3
.venv/Scripts/python -m openaudiofix repair interview.wav -m declip,glitch -o interview_fixed.wav
.venv/Scripts/python -m openaudiofix repair interview.wav -m declip --float -o interview_float.wav
.venv/Scripts/python -m openaudiofix repair host.wav --preset studio.json -o host_fixed.wav
.venv/Scripts/python -m openaudiofix speech host.wav guest.wav --out-dir edit
```

`scan` 會標示需要等到修復時判斷的項目、太短的片段與取樣率限制。`repair` 會輸出 WAV 與修復清單 CSV。只有訊號改變時才會另存差異音 WAV，也可用 `--no-diff` 略過。使用 `--preset` 前，請先從「修復預設」匯出 `studio.json`。

`speech` 會將多個輸入視為同一次錄音的分軌，每軌分別產生人聲、移除音軌和文字標記。各軌取樣率須相同，長度差距須在 10 毫秒內。

請使用新的輸出名稱。同一次操作若會覆寫輸入、預設、模型或另一份輸出，程式會先停止。**沿用舊的輸出名稱仍可能覆寫先前的成果。**

## 匯出時會改動哪些聲音

使用削波修復或 Glitch 等局部修復時，標準整數 PCM WAV（格式碼 1、16/24/32 位元）在零增益且成功進行位元組修補時，修復區間外的原始資料會保留。實際寫檔結果會顯示在匯出視窗。全段處理、改變增益或格式轉換可能影響整份音訊。

浮點 WAV 能保留超過 0 dBFS 的峰值，高精度來源轉換後可能有捨入差異。差異音是原始訊號減去處理後的訊號，試聽增益另行調整。人聲與移除軌相加對應到語音步驟的輸入，受匯出增益與量化精度影響。

## 文件

| 主題 | 位置 |
|---|---|
| 各修復模組的運作原理 | [docs/how-it-works.md](docs/how-it-works.md)（英文） |
| 工作資料夾、主機名稱、模型位置 | [docs/configuration.md](docs/configuration.md)（英文） |
| Voice 外掛的安裝、控制項、建置與測試 | [native/README.zh-TW.md](native/README.zh-TW.md) |
| 修復標記 CSV 的欄位 | [docs/daw-markers.zh-TW.md](docs/daw-markers.zh-TW.md) |
| 版本驗收與逐項測試清單 | [docs/verification.zh-TW.md](docs/verification.zh-TW.md) · [test-matrix.zh-TW.csv](docs/test-matrix.zh-TW.csv) |
| 各版本的變更 | [CHANGELOG.zh-TW.md](CHANGELOG.zh-TW.md) |
| 回報安全性問題 | [SECURITY.md](SECURITY.md)（英文） |

## 專案現況

| 項目 | 版本 | 取得方式 |
|---|---|---|
| 網頁版與命令列 | 0.5.0 加上[尚未發布的變更](CHANGELOG.zh-TW.md#尚未發布) | 從 `main` 原始碼建置 |
| 已發布的應用程式版本 | 0.2.0 | [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases/tag/v0.2.0) 與 Docker 映像 |
| Voice 外掛 | 1.0.1，Windows x64 VST3，macOS 通用 VST3 與 Audio Unit | [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases) |

| 版本 | 主要變更 | 公開測試項目 |
|---|---|---:|
| [0.5.0](CHANGELOG.zh-TW.md#050) | 麥克風同步、混音與對齊分軌、四個 CPU 修復模組、內建範例 | 768 |
| [0.4.0](CHANGELOG.zh-TW.md#040) | 獨立批次、修復預設、局部試修、響度副本與影片交付 | 616 |
| [0.3.0](CHANGELOG.zh-TW.md#030) | A/B 循環、逐筆保留原音、歷史版本還原 | 593 |
| [0.2.1](CHANGELOG.zh-TW.md#021) | 清理後重匯人聲、片段導覽與匯出資訊修正 | 581 |

各版數量包含沿用的測試。2026-12-19 在 Windows 以 `92d8fac` 驗收，768 項公開測試全部通過。另測 RTX 5070 Ti 與兩小時合成錄音混音，未執行 Docker 測試。Chrome、Edge 通過所有瀏覽器流程。Windows 的 Playwright Firefox 需靜音，WebKit 未通過音訊播放。

## 參與貢獻

回報問題時，附上一小段能公開分享的音檔最有幫助。歡迎新增修復模組和介面語言，請看 [CONTRIBUTING.md](CONTRIBUTING.md)。每個問題修正都會補上回歸測試。

開發者備妥前端、Python 與原生建置工具後，可在根目錄執行 `python tests/check_all.py --native --full`，一次驗證[外掛、網頁、共用預設和離線修復](CONTRIBUTING.md#optional-native-work)。

## 授權

本專案自行撰寫的程式採 [MIT](LICENSE)。包含 JUCE 的外掛另有[授權條件](native/README.zh-TW.md#授權與分發)。第三方元件列在 [THIRD_PARTY.md](THIRD_PARTY.md)。本專案與 iOS、macOS 的 AudioFix 應用程式及 npm 的 `afix` 套件無關。
