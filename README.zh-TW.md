<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>在自己的電腦上修復錄音與混音。</strong><br>
  修復爆音與跳音，逐筆試聽前後差異。</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>聽範例</strong></a> ·
    <a href="#快速開始">快速開始</a> ·
    <a href="native/README.zh-TW.md">Voice 外掛</a> ·
    <a href="CHANGELOG.zh-TW.md">版本更新</a> ·
    <a href="docs/how-it-works.md">運作原理</a> ·
    <a href="README.md">English</a>
  </p>
</div>

**[開發中](CHANGELOG.zh-TW.md#尚未發布)**　新增 DAW 用的 [OpenAudioFix Voice 外掛](native/README.zh-TW.md)，網頁版也可以下載對應混音時間軸的修復標記。兩項功能都在目前的原始碼中。

**[v0.5.0 新功能](CHANGELOG.zh-TW.md#050)**　多支麥克風可以先對齊，再匯出混音與分軌。另新增電流嗡聲、嘴音、噴麥、齒音四個 CPU 修復模組。已有專案請先看[升級方式](#升級方式)。

![OpenAudioFix v0.5.0 繁中審聽工作區，波形與頻譜圖旁列出 11 筆修復，合併為 8 個試聽段](docs/screenshots/v050-studio-zh-TW.png)

## 為什麼用 OpenAudioFix

同一個字可以來回聽原音和每個步驟的處理結果，挑出想保留原音的地方，也能還原先前版本。本機架設時，瀏覽器把音檔送到自己電腦上的伺服器，不需雲端帳號。

**[試聽 10 秒的真實錄音](https://romanticamaj.github.io/openaudiofix/)**。這段錄音有 228 處削波、3 處掉樣本，修復後 94.5% 的樣本維持原樣。播放時可切換原始、處理後與差異音。

<img src="docs/assets/peaks.svg" alt="真實錄音的 18 毫秒片段，顯示修復前被切平的波峰與重建後的波形。">

| 手上的素材 | 匯入時怎麼選 | 可以做什麼 |
|---|---|---|
| 一份錄音或影片 | 「新增專案」拖入一個檔案 | [逐筆審聽](#審聽與版本)，另存 WAV 或相容的影片。 |
| 同一集節目，每人一支麥克風 | 「同一集的多軌錄音」 | [對齊後混音](#同步與混聽)，也能依各軌原長分別匯出。 |
| 多集節目或彼此無關的錄音 | 「獨立批次」 | [批次處理](#批次處理試修與交付)，只重試失敗檔案，先下載已完成的成果。 |
| DAW 裡的人聲音軌 | [OpenAudioFix Voice](native/README.zh-TW.md) | 邊聽邊調整電流嗡聲、噴麥與齒音，再用 A／B 比較。 |

## 快速開始

以下指令適用於 **v0.5.0 原始碼**。請在有 `pyproject.toml` 和 `web/` 的專案根目錄執行。已發布版本的原始碼可至 [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases) 下載。[v0.2.0 Docker 映像](https://github.com/romanticamaj/openaudiofix/blob/v0.2.0/README.zh-TW.md#快速開始)尚未包含歷史版本、獨立批次與混音功能。

### 升級方式

先停掉舊伺服器，備份「設定 → 儲存空間」所列的**整個工作資料夾**，包含 `afix.db`、原始錄音及修復成果。Docker 使用者請備份 `openaudiofix-data` 資料卷。以新版開啟原有資料，若需回到舊版，請先還原備份。曾在舊版清理過「只留人聲」的專案，請看[重新匯出說明](CHANGELOG.zh-TW.md#從-02x-升級)。

### 從原始碼啟動

以下方式擇一使用。Windows、macOS 與 Linux 本機安裝需準備 Python 3.10 至 3.12、Node.js 22 和 npm，並確認可直接執行 `ffmpeg` 和 `ffprobe`。

#### Windows 本機啟動

請在 PowerShell 執行。安裝完成後，再次啟動只需執行最後兩行。

```powershell
python -m venv .venv
.venv/Scripts/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
$env:AFIX_WEB_DIST = (Resolve-Path web/dist).Path
.venv/Scripts/python -m server.launcher
```

<details>
<summary><strong>macOS 或 Linux 本機啟動</strong></summary>

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
AFIX_WEB_DIST="$PWD/web/dist" .venv/bin/python -m server.launcher
```

</details>

<details>
<summary><strong>Docker Compose 從這份原始碼建置</strong></summary>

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

啟動後開啟 <http://127.0.0.1:8765/>。伺服器預設只接受本機連線。本機安裝可按 **Ctrl+C** 停止伺服器。需要 NVIDIA 降噪時，可從「模組與模型 → 背景修復」安裝套件及模型，約需 6 GB。工作資料夾、模型位置與主機名稱詳見[設定說明（英文）](docs/configuration.md)。

### 不用自己的音檔也能試修

1. 選「新增專案 → 用 10 秒範例試修」。程式會在本機合成雙聲道錄音，插入 32 處掉樣本，再用 CPU 進行 Glitch 修復。這個內建練習與頁首的線上實錄示範使用不同素材。
2. 展開波形下方的「範例錄音」，點選時間放大查看。按 **1** 聽原始、**2** 聽處理後、**3** 聽調過增益的差異音。安靜處可能不需要修復，修復筆數可能少於 32。
3. 按「匯出」後選擇資料夾或下載副本。展開已儲存的檔案數量，可核對實際路徑和同名檔案的編號。刪除專案時工作檔會一併移除，請先另存需要的成果。範例專案可直接刪除。

## 能修什麼

| 模組 | 修復內容 | 需要 |
|---|---|---|
| **削波修復** | 輸入音量過大被切平的峰值 | CPU |
| **Glitch 修復** | 錄音介面緩衝掉樣本造成的噠噠聲和跳音 | CPU |
| **電流嗡聲** | 穩定的 50 或 60 Hz 底噪與諧波 | CPU，手動啟用 |
| **嘴音** | 短促、孤立的嘴部雜音 | CPU，手動啟用 |
| **噴麥** | 語音附近的低頻氣流衝擊 | CPU，手動啟用 |
| **背景修復** | 用 MossFormer2 降低雜音和空間聲 | NVIDIA GPU，選用 |
| **齒音** | 取樣率至少 12 kHz 的錄音中，持續且刺耳的高頻摩擦音 | CPU，手動啟用 |
| **只留人聲** | 將偵測到的語音區間以外的聲音靜音，移除部分另存一軌 | CPU |

四個手動啟用的模組在掃描後仍預設關閉。展開「局部試修」，選取疑似嘴音、噴麥或齒音的位置，可自動填入附近範圍並啟用該模組。聽聽看子音是否自然，再調整強度。強度為 0 時保留原音。電流嗡聲自動模式會找穩定基頻及諧波，手動指定 50 或 60 Hz 可能影響持續的低音。

「只留人聲」首次使用時可能會下載 Silero 語音模型。與說話重疊的背景聲仍可能保留。若手邊有 WAV 或 FLAC，建議優先使用。

## 審聽與版本

在修復紀錄切換到「優先試聽」，先聽各類問題的代表片段，並標記為「已聽」或「待確認」。語音空檔依長度排序，其他局部修復依改動的訊號能量排序。相鄰的多筆修復可能合併為一個試聽段。

| 快捷鍵 | 操作 |
|---|---|
| **空白鍵** | 播放或暫停。 |
| **1** / **2** / **3** | 在同一位置切換原始、處理後或差異音。 |
| **←** / **→** | 跳至上一段或下一段。 |
| **L** | 循環試聽目前片段，可選前後各 0.25 到 5 秒。 |
| **Shift+L** | 交替播放原始與處理後的聲音，再按一次停止循環。 |

「這一筆保留原音」會把該步的指定聲道和範圍換回此步輸入，後續步驟仍會運算。每次修改都會建立新版本。歷史版本可試聽、下載浮點 WAV 或還原，還原後可再次匯出完整檔案。各版共用來源，其他資料各自存放。清理中間檔只作用於目前版本。若需回收舊版空間，請在歷史版本中刪除。重新選擇整條修復流程會從原始來源重新開始。

## 批次處理、試修與交付

- 使用**獨立批次**處理多集節目時，可只處理新加入的檔案、重試失敗項目，或先打包已完成的成果。ZIP 的 `batch-summary.json` 列出每個檔案的狀態、設定與錯誤。多支麥克風錄同一集時，沿用預設的多軌專案。
- **修復預設**可儲存已勾選的模組和參數。匯出 JSON 後，可在另一台電腦匯入，或在命令列使用。匯入時遇到同名預設，可改名後「另存副本」，也可以取消。舊預設會保留，按「套用」才會修改目前的音軌設定。預設不含錄音和模型，所需模組須另行安裝。
- 開始修復前或重新選擇模組時，可在**局部試修**輸入起訖秒數，最長 30 秒。系統會依需求分析全檔的削波門檻、跳音格點及噪音底，再取前後最多各 3 秒處理。只播放選取範圍，原音與結果共用試聽增益。只保留最後一次試修。邊界、模型及前序步驟可能讓完整修復略有不同。
- **響度分析與發佈副本**可比較原音與修復母檔。指定目標響度和真峰值上限，另存 24-bit WAV。固定增益會先遵守峰值上限，可能比目標安靜。輸出後會重測。靜音或不足 400 毫秒的片段無法指定響度。
- 匯入 **MP4 或 MOV** 時先選音軌。完成後可將該軌以 AAC 編碼換回，另存新影片。其他音軌、影像和字幕沿用原串流。若容器、編碼或時間軸無法保留，請另用 WAV。

## 同步與混聽

同一集的分軌掃描完畢後，在多軌專案展開「同步與混聽」。按「檢查同步」後，程式以第一軌為基準，在前後各 30 秒內比對共同聲音。核對位移與極性後再按「套用估算值」。一次拍手可以推估起點，時鐘漂移需要多個不同時刻的比對結果。沒有足夠證據的音軌會保留手動設定。

1. 選原始分軌，或所有分軌都修好後選修復後分軌。位移為正會延後起點，漂移為正會拉長音軌。各軌波形分別縮放，請以試聽判斷音量。
2. 拖曳共同播放頭，選取最多 30 秒，按「試聽混音」。可改音量、獨聽、靜音或反轉極性。若某支麥克風收到另一支較小聲的副本，可按「試用 9 dB」，先試聽兩人同時說話的段落，再決定要不要加強抑制。按「儲存設定」留給下次使用。
3. 「匯出混音與分軌」會另做 48 kHz 立體聲混音、對齊分軌和 JSON 紀錄。混音為 24-bit WAV，樣本峰值上限 −1 dBFS。浮點分軌包含極性與串音處理，保留調整音量、獨聽和靜音前的聲音。短段試聽與整份混音各自計算峰值保護。原本的分軌匯出保留原取樣率與長度。

目前開發版可以另行下載[修復標記 CSV](docs/daw-markers.zh-TW.md)。使用修復後的分軌匯出混音，標記會換算到同一條 48 kHz 時間軸，包含每筆修復、保留原音的決定、軌名、是否送到混音和最新審聽狀態。原本的 ZIP 不變。各 DAW 接受的欄位和時間格式可能不同，請先校對一個已知位置。

目前開發版另有四項混音調整。匯出前會顯示成品大小與所需空間，可改選「只要混音」。每支麥克風可以各自選用原始或修復後的聲音。混音完成後會顯示整體響度、真峰值與樣本峰值，可另存有上限的交付副本。單軌審聽可先累積多筆保留決定再一次套用，循環區段可用未壓縮音訊比對。詳見[版本更新紀錄](CHANGELOG.zh-TW.md#尚未發布)。

開始新一次混音匯出時，舊成果只會保留上一次成功的混音。請在再次匯出、更換修復版本或刪除輸入前，先下載要保留的成果。若輸入版本已變更，必須還原原版本或重新混音才能下載對應成果。

<details>
<summary>查看雙麥克風對齊及混音試聽畫面</summary>

![主持人與來賓的兩條波形，顯示 10 個吻合點、位移與漂移估計值，以及混音試聽控制](docs/screenshots/v050-mix-zh-TW.png)

</details>

## 匯出時會改動哪些聲音

使用削波修復或 Glitch 等局部修復時，標準整數 PCM WAV（格式碼 1、16/24/32 位元）在零增益且成功進行位元組修補時，修復區間外的原始資料會保留。實際寫檔結果會顯示在匯出視窗。全段處理、改變增益或格式轉換可能影響整份音訊。浮點 WAV 能保留超過 0 dBFS 的峰值，高精度來源轉換後可能有捨入差異。差異音是原始訊號減去處理後的訊號，試聽增益另行調整。人聲與移除軌相加對應到語音步驟的輸入，受匯出增益與量化精度影響。

## 操作畫面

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

## Voice 音訊外掛

[OpenAudioFix Voice 的安裝與建置方式](native/README.zh-TW.md)也收在這個儲存庫。外掛有獨立版本與測試，使用網頁版、Python 或 Docker 不必編譯 JUCE。DAW 播放時不必開伺服器。兩邊可以交換[共用修復預設](native/presets/)，若使用嗡聲抑制，請明選 50 Hz 或 60 Hz。網頁和命令列保留完整的八個離線模組。

開發者備妥前端、Python 與原生建置工具後，可在根目錄執行 `python tests/check_all.py --native --full`，一次驗證[外掛、網頁、共用預設和離線修復](CONTRIBUTING.md#optional-native-work)。

<details>
<summary>查看可縮放的繁中外掛與 A／B 比較</summary>

![OpenAudioFix Voice 啟用 60 Hz、噴麥及齒音處理，顯示輸入輸出峰值](docs/screenshots/voice-zh-TW.png)

</details>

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

## 版本更新與測試

| 版本 | 主要變更 | 公開測試項目 |
|---|---|---:|
| [0.5.0](CHANGELOG.zh-TW.md#050) | 麥克風同步、混音與對齊分軌、四個 CPU 修復模組、內建範例 | 768 |
| [0.4.0](CHANGELOG.zh-TW.md#040) | 獨立批次、修復預設、局部試修、響度副本與影片交付 | 616 |
| [0.3.0](CHANGELOG.zh-TW.md#030) | A/B 循環、逐筆保留原音、歷史版本還原 | 593 |
| [0.2.1](CHANGELOG.zh-TW.md#021) | 清理後重匯人聲、片段導覽與匯出資訊修正 | 581 |

各版數量包含沿用的測試。2026-12-19 在 Windows 以 `92d8fac` 驗收，768 項公開測試全部通過。另測 RTX 5070 Ti 與兩小時合成錄音混音，未執行 Docker 測試。Chrome、Edge 通過所有瀏覽器流程。Windows 的 Playwright Firefox 需靜音，WebKit 未通過音訊播放。詳見[版本驗收](docs/verification.zh-TW.md)及[逐項測試清單](docs/test-matrix.zh-TW.csv)。

## 參與貢獻

回報問題時，附上一小段能公開分享的音檔最有幫助。歡迎新增修復模組和介面語言，請看 [CONTRIBUTING.md](CONTRIBUTING.md)。每個問題修正都會補上回歸測試。

## 授權

本專案自行撰寫的程式採 [MIT](LICENSE)。包含 JUCE 的外掛另有[授權條件](native/README.zh-TW.md#授權與分發)。第三方元件列在 [THIRD_PARTY.md](THIRD_PARTY.md)。本專案與 iOS、macOS 的 AudioFix 應用程式及 npm 的 `afix` 套件無關。
