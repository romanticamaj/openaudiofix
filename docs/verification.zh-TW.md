# OpenAudioFix 版本驗收

**2026-12-19 本機實測**　Windows、Python 3.10.11，原始碼 `92d8fac`。執行 `tests/check_all.py --full` 後，五層全部通過，結束碼為 0。共 768 項公開測試。以下為該次的執行時間，實際時間會隨機器與系統負載變動。

| 檢查 | 結果 | 耗時 |
|---|---|---:|
| TypeScript 型別檢查 | 通過 | 4 秒 |
| Vitest | 36 個檔案、269 項通過 | 10 秒 |
| 正式建置 | 通過 | 9 秒 |
| Chromium 端對端 | 9 項通過 | 108 秒 |
| Python，含慢速案例及已驗證的 Silero | 490 項通過，未跳過，依標記排除 1 項 Docker | 2,320 秒 |

每一版的試跑方式與可重現項目列在下方。安裝包、跨版升級、其他瀏覽器、真實 GPU 及兩小時混音另行執行，沒有重複計數。未使用私人測試錄音，沒有啟動 Docker 或執行遠端 CI。

## 重跑完整公開測試

執行完整公開套件（含長時間測試）時使用已安裝開發及伺服器依賴的 Python，先在 web 執行 `npm ci` 與 `npx playwright install chromium`。專案的 Python 3.10–3.12 測試環境需有 `.[server,dev]` 及可用的 FFmpeg／ffprobe。

```powershell
.venv/Scripts/python tests/check_all.py --full
```

整套包含 TypeScript、Vitest、正式建置、Chromium、Python。Docker 與私人素材另列。所有專案都使用隔離測試目錄，清理與刪除測試不可指向正式工作資料。公開的語音鏈測試使用可重現的能量偵測替身。若 AFIX_MODELS 內有雜湊符合版本的 Silero，再跑真實錄音整合測試。

測試中的 GPU 安裝流程會讀取目標 Python 的 pip 版本。若使用 uv 建立純淨測試環境，可用 `uv venv --seed`，或在該環境執行 `python -m ensurepip --default-pip`。僅有 uv 本身時，這個檢查無法取得目標環境的 pip 版本。

## 四版測試清單

[下載逐項對照表（CSV）](test-matrix.zh-TW.csv)可用功能、測試層或原始檔篩選。每列保留實際測試名稱。「涵蓋」表示該版收錄這個案例。空白表示尚未加入。下表的數量包含之前各版沿用的案例。

| 版本 | 原始碼檢查點 | Python | Vitest | Chromium | 本版合計 | 本版新增 |
|---|---|---:|---:|---:|---:|---:|
| v0.2.1 | `5df9782` | 350 | 228 | 3 | 581 | 11 |
| v0.3.0 | `6ead973` | 355 | 235 | 3 | 593 | 12 |
| v0.4.0 | `ea3e13a` | 370 | 241 | 5 | 616 | 23 |
| v0.5.0 | `92d8fac` | 490 | 269 | 9 | 768 | 152 |

- **基準**　v0.2.0（`df74173`）有 570 個公開案例，分別為 344、223、3。追蹤到 v0.5.0 時，565 個案例名稱保留，4 個依「先削波，再修 Glitch」調整，1 個改為檢查匯出格式摘要。這五個情境均歸入原有案例。四版合計增加 198 個獨立案例。
- **收錄方式**　從各個檢查點列出 `pytest --collect-only -q -m "not private and not docker" tests`、`vitest run --reporter=json` 和 `playwright test --list --reporter=json`。以測試層、來源檔與案例名稱識別，參數化測試分開列出。型別檢查、正式建置、額外瀏覽器與實機檢查另計。
- **分段執行**　v0.2.1 的 349 項通過後，補齊 pydub 再跑原先跳過的 1 項。v0.3.0、v0.4.0 各有 2 項參考音訊比對另用原始運算環境執行。以上皆計入各版的 Python 數量，每個案例只計一次。
- **多瀏覽器**　v0.5.0 的 Chromium、Chrome、Edge 各跑相同的 9 個流程。Edge 曾在套用後短暫顯示舊位移，修正後另連跑 5 次同步混音流程，確認輸入中的小數、重新整理後設定、下載清單中的位移與漂移。手機版尺寸採桌面瀏覽器模擬。
- **錯誤恢復**　將範例的預覽請求換成無效 WebM，確認 320 × 560 px 捲到頁尾仍能看見錯誤與播放鍵，恢復正常檔案後再按播放。另測瀏覽器拒絕播放、播放器尚未回應、切換音源後才收到失敗通知、輸出裝置中斷。側欄用七個專案與延遲回應驗證目前項目和改名結果。專案清單另外模擬刪除晚於查詢開始、卻早於查詢完成，確認已刪除項目不會重新出現。瀏覽器同時核對刪除回應、重新查詢回報 404 與表格更新。
- **頻譜圖快取**　[API 測試](../tests/server/test_api.py)讓兩個請求同時產生相同的 PNG，模擬 Windows 讀取中禁止替換檔案，並驗證每個請求都得到完整圖檔。另測快取剛被移除，以及磁碟寫滿留下半份檔案的情況。這三種情況都能直接使用記憶體中的圖檔，且不會把未完成的內容當成正式快取。

### 瀏覽器實測與限制

其他瀏覽器與下方的版面量測採用 `81f3cb8` 的前端。最終檢查點 `92d8fac` 沿用同一份網頁原始碼，另調整伺服器關閉與資料庫連線。

| 本機環境 | 確認的結果 | 限制 |
|---|---|---|
| Playwright Chromium 131、Chrome 159、Edge 159 | 各 9 / 9。含本機伺服器、實際音檔解碼、播放進度、錯誤復原、重新整理與下載 | 只將 Chromium 這一組計入上表 |
| Playwright Firefox 151 | 測試頁的媒體元素設為靜音後，9 / 9。保留瀏覽器原生解碼、切換及時間軸 | 未靜音時 Windows 音訊輸出發生 `OnMediaSinkAudioError`，未驗證喇叭輸出 |
| Windows Playwright WebKit 26.5 | 先前 8 個流程中有 4 個在播放時失敗。另以新版實測，10 秒後出現等待提示。320 × 560 px 捲到底仍能暫停、重試、匯出含 4 個檔案的 ZIP，再刪除專案 | 獨立測試頁直接播放 WAV、WebM、MP3 的 Blob 均回報 `NotSupportedError`。這個環境未通過音訊播放，不能據此推論 Safari 結果 |

手機尺寸由桌面瀏覽器模擬，沒有測試實體手機或 macOS Safari。桌面測試觀察播放時鐘、狀態和資料，無法評斷音質。這些額外瀏覽器結果是本機實驗，預設的完整公開測試只需安裝 Chromium。

## 安裝包驗證

本次在 Windows 的三個獨立環境，使用同一個 v0.5.0 wheel 檢查 Python 3.10.11、3.11.15、3.12.13，全部成功。3.11 與 3.12 在修正前能完成處理，但關閉測試伺服器後，作業系統仍回報 `afix.db` 被占用。修正後，伺服器在關閉時主動釋放每個執行緒擁有的連線，背景模型作業自行結束連線。測試程式只關閉自己建立的 CPU 工作程序連線。

- [API 生命週期測試](../tests/server/test_api.py) 刻意保留已開啟的連線參照，驗證正常關閉、啟動失敗、資料庫改名與重啟，避免記憶體回收掩蓋未關閉的連線。
- [GPU 工作管理測試](../tests/server/test_gpu_manager.py) 暫停模擬的硬體自測，在伺服器結束後才允許回傳。結果仍能寫入，且不會再啟動新的背景程序。


[安裝後檢查](../tests/check_install.py)使用全新 CPU 環境，檢查程式集位置、版本、模組及 GPU 依賴清單。透過安裝得到的 `afix` 執行含中文檔名與預設的分析及修復，確認音檔、差異檔及 CSV。再把網頁正式建置結果掛到本機測試伺服器，實際透過 HTTP 建立範例、執行 CPU 工作。接著用 6 個執行緒在 318、858、1024 三種寬度各取得 12 張頻譜圖，核對 PNG 標頭、結尾、尺寸與每組內容一致，並確認無暫存檔殘留。最後讀回 ZIP 內雙聲道 480,000 幀 WAV，再刪除測試專案。前端靜態資產須另行建置。可從原始碼根目錄重跑，例如在有 uv、Python、FFmpeg 與前端依賴的 PowerShell 環境中執行以下指令。

```powershell
npm --prefix web run build
uv build --wheel --out-dir .venv/dist
python -m venv .venv/wheel-test
.venv/wheel-test/Scripts/python -m pip install ".venv/dist/openaudiofix-0.5.0-py3-none-any.whl[server]"
.venv/wheel-test/Scripts/python -I tests/check_install.py
```

### 額外的 Python 版本檢查

在 Windows 以專案 CI 的選取條件另外驗證 Python 3.11.15 及 3.12.13，兩邊各通過 476 項。JUnit XML 中 476 組測試檔與案例名稱相同，沒有失敗或跳過。這兩輪排除 14 個慢速案例和 1 個 Docker 案例，使用獨立設定、同一份已驗證的 Silero 與單執行緒 OpenBLAS。這些重跑次數未加入上表。

```powershell
python -m pytest -q -m "not private and not docker and not slow" tests
```

## 跨版本實測

用 [升級檢查](../tests/check_upgrade.py) 從 v0.2.0 建立雙軌專案。依序在各版原始碼開啟同一個暫存資料庫，驗證清理後重匯、標為待確認、重新修復、還原、命名預設、試修和混音。每階段都從群組 ZIP 讀回兩個 WAV，分別比對 v0.2.0 的 SHA-256，檢查匯出內容有無變動。這裡驗證沿用相同成果時的相容性。啟用新模組後聲音可能改變。實測由 v0.2.0 逐版升至 v0.5.0，五個檢查點的兩軌都與起始檔逐位元相同。

提供前面四個版本的原始碼根目錄，最後一個預設為目前版本。每個目錄必須包含該版的 tests、server、openaudiofix。可用 Git archive 將各版取到獨立暫存資料夾。

```powershell
.venv/Scripts/python -m tests.check_upgrade .venv/verify020 .venv/verify021 .venv/verify030 .venv/verify040
```

- [範例 API](../tests/server/test_example.py) 與 [繁中瀏覽器操作](../web/e2e/example.spec.ts) 驗證首次語言、免上傳試修、已知位置、播放、重整、手機返回與重跑、桌面收合、刪除及磁碟不足。
- [資料庫](../tests/server/test_db.py) 令兩個連線同時讀取舊欄位，再競爭升級。另測 WAL 初始化鎖定，只重試短暫鎖定，其他 I/O 錯誤直接回報。
- [分軌匯出](../tests/server/test_groups.py) 實測 10 秒 48 kHz 與 12 秒 44.1 kHz，保留各自的取樣率、PCM24 與樣本數。另以 [四份同名檔案](../tests/server/test_settings_api.py) 同時匯出，檢查內容不互蓋、保留原有 .part、磁碟寫滿仍顯示先前成功路徑並能下載 ZIP。
- 實際介面可見[手機掃描結果](screenshots/v050-scan-zh-TW.png)、[桌面審聽](screenshots/v050-review-zh-TW.png)、[手機審聽](screenshots/v050-mobile-zh-TW.png)及[同步與混聽](screenshots/v050-mix-zh-TW.png)。畫面來自合成錄音與 CPU 測試環境。

### 同一段錄音的版面量測

用五個版本各自的正式建置，在 Chromium 開啟相同的 10 秒、48 kHz 雙聲道合成錄音。語言選繁體中文，執行 Glitch 修復，切到差異音，等頻譜與字型載入。視窗高度固定為 820 px，從頁首往下量元素上緣，單位為 CSS 像素。「首屏可操作」要求捲動前完整看見播放鍵和音源切換列。

| 視窗寬度 | 播放鍵 Y，v0.2.0 | v0.2.1 至 v0.4.0 | v0.5.0 | 音源切換列 Y，v0.2.0 → v0.5.0 | 波形寬度，v0.2.0 → v0.5.0 |
|---:|---:|---:|---:|---:|---:|
| 1440 | 636 | 636 | 599 | 155 → 155 | 570 → 858 |
| 1100 | 786 | 636 | 636 | 219 → 155 | 230 → 538 |
| 768 | 837 | 688 | 688 | 270 → 207 | 214 → 502 |
| 390 | 1369 | 768 | 768 | 869 → 129 | 364 → 364 |
| 320 | 1494 | 768 | 768 | 927 → 129 | 294 → 294 |

v0.2.0 只有 1440 px 符合條件，1100 px 的播放鍵底端位於 822 px，超出視窗 2 px。自 v0.2.1 起，每版五種寬度都能直接試聽，兩種手機寬度的播放鍵底端均位於 810 px。全部 25 組畫面均無整頁水平溢出。新版在試聽區下方增加操作項目，例如 390 px 的整頁高度由 2006 增至 2557 px。

### 另外用八份素材走完交付流程

以下數值來自 v0.5.0 本機 API。可用既有的公開測試輸入核對。人工聽感另行記錄，不以自動測試代填。

| 素材 | 操作 | 本機結果 |
|---|---|---|
| [10 秒 Glitch](../tests/regression/public_cases.py) | 處理後保留第一筆的原音，再還原 | 第一筆約在 0.604 秒。套用數從 17 筆變為 16 筆。還原後兩個 WAV 都與第一次相同 |
| [44.1 kHz 純音](../tests/server/test_delivery.py) | 與 Glitch 分開批次處理，另做 −16 LUFS 副本 | ZIP 有兩個 WAV 和一份摘要。原音 −23.05 LUFS，副本 −15.95 LUFS、−12.95 dBTP |
| [雙音軌 MP4](../tests/server/test_delivery.py) | 替換第二條 AAC 音軌 | 影音起點容差 24 ms。旋轉 90°、預設音軌、語言未改。第一音軌、影像及字幕串流內容相同 |
| [人聲問題合成訊號](../web/e2e/advanced.spec.ts) | 只開啟四個選用模組 | 右聲道辨識 60 Hz 嗡聲，左聲道在約 0.76、2.37、3.97 秒有嘴音、噴麥、齒音紀錄 |
| [兩支麥克風 A、B](../tests/test_sync.py) | 7 秒、16 / 48 kHz，B 位移 −120 ms、漂移 +118 ppm，以 9 dB 抑制漏音 | 估計 −119.999 ms、+117.666 ppm。匯出 341,760 幀立體聲，另有兩分軌與設定檔 |
| [公開 MP3](demo/before.mp3) | Glitch 後接 Silero，連續清理兩次再重新匯出 | 兩個 WAV、CSV、文字標記和 JSON 五檔逐一比對內容相同 |
| [預設 JSON](../tests/server/test_creator.py) | 建立、下載、刪除、重新匯入 QA Glitch | 結構版本 1，只有 Glitch 模組，沒有夾帶音訊 |

## 0.2.1　匯出與介面修補

| 功能 | 驗收標準 | 自動化測試 |
|---|---|---|
| 清理與重啟 | 1、2、3 步處理，連續清理 2 次，重啟後單軌和群組重匯成功。檔案內容相同。舊版缺檔時，在寫入前回報 409 | [語音模組](../tests/test_speech_module.py) |
| 真實語音模型 | 公開 MP3 經 Glitch 與 Silero 後，清理再匯出。兩軌重組誤差小於 2×10⁻⁷ | 同上，real_vad_cleanup_smoke |
| 磁碟統計 | 空間清單能容忍並行重建快取，分開來源大小、專案用量與可清理大小 | [儲存](../tests/server/test_storage.py)、語音模組 |
| 峰值與精度 | 零增益／捨入邊界仍警告。PCM32 轉 float 可保留超峰，精度改變不宣稱逐位元保留 | [音訊 I/O](../tests/test_io.py)、[輸出選項](../web/src/components/project/OutputChoice.test.tsx)、[匯出視窗](../web/src/components/project/ExportDialog.test.tsx) |
| 步驟順序 | 設定、送出的模組清單、實際處理、修復篩選同序 | [模組選擇](../web/src/components/project/useModuleChoice.test.tsx)、[執行鏈](../tests/test_chain.py) |
| 試聽 | 第一秒多個跳點、篩選連動、單段多筆、正負與零差異增益、切換不中斷 | [播放](../web/src/transport.test.ts)、[工作區](../web/src/components/project/Workspace.test.tsx)、[專案頁](../web/src/pages/ProjectPage.test.tsx) |
| 窄螢幕 | 320、390、768、1100、1440 寬，高 820 px，首屏能播放和切換，整頁不橫向溢出 | [單軌瀏覽器流程](../web/e2e/main.spec.ts) |
| 保持既有行為 | 上傳、試聽、改名、切換語言、下載、群組逐軌匯出、ZIP 與刪除 | [單軌](../web/e2e/main.spec.ts)、[多軌](../web/e2e/multitrack.spec.ts) |

### 額外 GPU 測試

在獨立測試環境內安裝核心套件與伺服器依賴，將 AFIX_MODELS 指向專用模型目錄，執行 `python -m openaudiofix gpu install`。再執行 [python -m tests.check_gpu](../tests/check_gpu.py)，驗證套件版本、CUDA 矩陣運算、MossFormer2 合成訊號、實際錄音降噪與 WAV 回讀。確認取樣率、長度、聲道、非靜音、無非有限數值、無超峰。此檢查不代表人工盲聽結論。

### 參考檔的運算環境

Windows 上驗證 [公開參考檔](../tests/regression/public_refs.json) 時使用建立參考檔時的預設 BLAS 執行緒設定。若自行指定 OPENBLAS_NUM_THREADS=1，未修改版本 df74173 的削波案例也會出現 384,000 個樣本中 1 個相差 1 個 PCM24 最低位的現象。切回預設再跑下列指令，保留既有 SHA-256 逐位元比對。

```powershell
.venv/Scripts/python -m pytest -q tests/regression/test_public_parity.py
```

## 0.3.0　審聽和版本

[播放控制](../web/src/transport.test.ts)、[排序](../web/src/components/project/fixListMath.test.ts)、[審聽互動](../web/src/pages/ProjectPage.test.tsx) 與 [瀏覽器操作](../web/e2e/main.spec.ts) 驗證同一區段的時間基準。[版本 API](../tests/server/test_versions.py) 使用雙聲道脈衝、下一步取樣、故意失敗的模組、舊資料庫和壓縮包。[語音](../tests/test_speech_module.py) 驗證淡入淡出、移除軌和標籤。

```powershell
.venv/Scripts/python -m pytest -q tests/server/test_versions.py tests/test_speech_module.py
npm --prefix web test -- src/transport.test.ts src/components/project/fixListMath.test.ts src/pages/ProjectPage.test.tsx
```


| 情境 | 驗收條件 |
|---|---|
| 單段循環 | 固定同一段落與前後文，播放頭不超出檔案，首尾和短檔都可返回。更換跳點、清除循環、重播與切換來源正常 |
| 自動 A/B | 原始與最後結果逐段輪替，同一時刻只有一個音源。使用真正的瀏覽器音訊時鐘驗證，差異音不可自動加入 |
| 優先試聽 | 顯示排序依據、候選時間和種類，保留已聽、待確認標記。篩選與跳轉位置一致 |
| 個別取捨 | 依樣本、聲道和步驟保留原音，其後步驟重新運算。波形、試聽、匯出和清單同版，重新開啟仍看得到決定 |
| 歷史版本 | 完成後重跑保留前版。取消、失敗、重啟、磁碟不足或其中一軌出錯均可找回原結果。拒絕過期編輯，舊專案能升級 |

## 0.4.0　創作者工作流程

| 情境 | 驗收條件 |
|---|---|
| 獨立批次 | 同一集多軌與多個獨立檔案不混淆。長短、取樣率不同也能處理。失敗單檔可重試，不重跑已完成檔案 |
| 預設 | 名稱、模組順序與參數可儲存、套用與刪除。缺少模組或參數超界時有提示，不靜默改寫 |
| 短段試修 | 可選起訖、保留上下文、比對同一段，試修不改變正式結果。測試超出邊界、極短檔與更改設定 |
| 響度 | 對照參考音訊確認 LUFS、true peak、峰值與靜音。選配響度輸出另存，不動修復母檔 |
| 影片 | 以測試影片驗證影像不重編，替換選定音軌，其餘音軌、字幕、時間軸和中繼資料保留。不支援情況明確提示 |

[預設、批次及試修 API](../tests/server/test_creator.py) 驗證同名、異取樣率、異長度、部分失敗、重試保留修復版本、ZIP 越權防護、CLI 匯入、模型不足、跨重啟、檔頭尾、取消和試修空間。用公開掉樣本素材與雙聲道模擬談話，驗證全檔偵測資訊用於短區間。另用 [GPU 測試](../tests/check_gpu.py) 實跑 CPU、CUDA、CPU 佇列和兩份 WebM 試聽。

[交付測試](../tests/server/test_delivery.py) 以 44.1、48、96 kHz 正弦波、靜音、短段、樣本間超峰與限制增益驗證輸出。MP4 和 MOV 素材有字幕、旋轉矩陣、兩種語言音軌及延遲起點。驗證影像、字幕、未選音軌的串流雜湊相同，選中音軌回讀為預期的新內容，時間、預設軌和語言標籤保留。

[實際操作](../web/e2e/creator.spec.ts) 從匯入接到下載。檢查重整後套用預設、批次清單、ZIP、另存響度副本、局部試修、切換、範圍過期、整檔執行、影片下載和窄版排版。對應元件回歸在 NewProjectPage、GroupPage、ProjectPage。

## 0.5.0　進階處理

| 情境 | 驗收條件 |
|---|---|
| 多軌時間軸 | 已知起點偏移、不同時鐘漂移、不同取樣率、正負位移和無共同訊號。預覽及輸出使用相同時間基準 |
| 混聽 | 單獨聽、靜音、音量、混音與分軌輸出。輸出不影響原分軌，峰值和最終長度有測試 |
| 串音 | 同一人被兩麥收錄時降低弱軌漏音。兩人同時發聲須保留各自聲音，訊號不足時不得整段靜音 |
| 電流聲 | 50 Hz、60 Hz 與諧波，乾淨對照、持續低音、短檔、不同取樣率和強度 |
| 嘴音、噴麥與齒音 | 每種都要有陽性、陰性、強度和旁通案例。確認局部修改有紀錄，保護未標記樣本、聲道、長度與有限數值 |

### 對應測試

- [同步估算](../tests/test_sync.py) 驗證正負位移、不同取樣率、時鐘漂移、單次拍手、單樣本拍板、極性相反、局部錯配與長度超過快取門檻的錄音。靜音、週期音、超出搜尋範圍與無關音軌應回報無法判斷。
- [混音運算](../tests/test_mix.py) 驗證首尾相關性、抗混疊、聲道、補零、靜音優先、獨聽、反相、播放片段和全段對齊。串音測試含兩人同講、笑聲、遠端延遲、近距離弱副本與可量測的衰減量。
- [混音 API](../tests/server/test_mixing.py) 透過真正的工作佇列驗證重新開啟、變更及還原輸入版本、音軌順序、磁碟不足、過期混音、串流範圍、雙重提交、處理途中和提交前取消、跨群組下載、刪除及檔案鎖。透過 soundfile 重讀 ZIP 內 WAV，核對 JSON、聲道、長度、取樣率、樣本峰值及同增益下與預覽逐樣本一致。
- [嗡聲](../tests/test_hum_module.py)、[人聲修復](../tests/test_voice_repairs.py) 涵蓋持續低音、顫音、低聲線、鼓擊、短子音、語音與靜音對照，另外測試兩個緊鄰事件和跨處理區塊的事件。全段嗡聲濾波會改變偵測到的聲道，其他三種修復應只改動標注範圍。
- [實際工作流程](../tests/server/test_voice_workflow.py) 對同一份立體聲檔比較網頁與 CLI 預設，跑短段試修、完整處理、指定聲道保留原音、清理中間檔，再回讀 WAV、CSV 及 JSON。另有 [Glitch 回歸](../tests/test_glitch_module.py) 保護 8、11.025、12、16 kHz。
- [瀏覽器](../web/e2e/advanced.spec.ts) 測 320、390、760、990、1200、1440 px。從上傳開始檢查時間估計、真實波形、獨聽時接續播放、串音建議、保存、重整與匯出。新模組先確認預設關閉，再測建議位置、試修、設定失效、正式修復及 CSV 和 WAV。
- [前端資料處理](../web/src/mixApi.test.ts) 和[群組頁](../web/src/pages/GroupPage.test.tsx) 檢查無解時的控制項、單一拍板保留手動漂移、取樣數進位、靜音、取消及過期檔案。獨立批次不可誤開混音。

### 示範人聲的對照實驗

把[公開錄音](demo/before.mp3)單聲道峰值調到 0.25，保留未加瑕疵的版本作為基準。每次只開一個模組，使用預設強度。嘴音、噴麥和齒音分別在 0.5、1.9、3.3、4.7、6.1、7.5、8.9 秒加入同類瑕疵。就各個加入的區間計算修復後與基準的誤差 RMS，再除以原先加入的瑕疵 RMS，換算為 dB。降低超過 3 dB 視為該區間有改善。

| 模組 | 有改善的區間 | 誤差變化中位數 |
|---|---:|---:|
| 嘴音 | 6 / 7 | −8.22 dB |
| 噴麥 | 7 / 7 | −6.42 dB |
| 齒音 | 7 / 7 | −5.28 dB |

6.1 秒的嘴音沒有改善。這些是已知時間與強度的合成干擾，無法推論自然錄音的命中率、誤判率或偏好。測試另會比對修復區間以外的原始樣本。對照用的錄音本身也可能有齒音或其他瑕疵。

另加入 60 Hz 與 120 Hz 的正弦干擾，振幅為 0.026 與 0.014。去除兩端各 0.5 秒後，預設強度 85% 的誤差下降 15.07 dB。另一聲道保留基準，輸出逐樣本相同。50、60、50.11 Hz 的較弱組合也有測試。兩個接近諧波但相位逐漸分離的持續長音應保持原樣。

```powershell
.venv/Scripts/python -m pytest -q tests/test_hum_module.py tests/test_voice_repairs.py tests/server/test_voice_workflow.py --junitxml=.venv/voice.xml -o junit_family=legacy
```

### 長檔混聽與匯出

[長檔測試](../tests/check_long_mix.py) 在暫存目錄建立兩條已解碼的合成單聲道音軌。第一軌 48 kHz、第二軌 44.1 kHz，包含同一非週期訊號。第二軌振幅乘以 0.22，設定 −128.6 ms 位移和 +136.75 ppm 漂移。以同步估計值混音，第二軌串音抑制設為 9 dB。兩次都找到 10 個對齊點，漂移估計為 +136.749 ppm。

| 錄音長度 | 開頭／結尾偏差 | 同步 | 混音與封裝 | 全長立體聲樣本幀 | 試聽比對幀數 | ZIP 位元組 |
|---|---:|---:|---:|---:|---:|---:|
| 60 分 | +0.0008 / −0.0028 ms | 1.783 秒 | 134.213 秒 | 172,823,631 | 407,631 | 3,802,121,883 |
| 120 分 | +0.0030 / −0.0042 ms | 2.321 秒 | 271.511 秒 | 345,647,261 | 431,261 | 7,604,241,776 |

測試使用實際的 CPU 佇列。兩次皆檢查開頭、中段、結尾的預覽與同增益的 PCM24 完整混音逐樣本一致，以及浮點分軌、檔頭、長度、ZIP 內所有項目的 CRC、清單、HTTP 206 部分下載與刪除。偏差由估計位移和漂移對照已知參數計算。這裡未計入長檔上傳、解碼與掃描，結果只適用於本機與這批合成訊號。

```powershell
# 暫存磁碟請分別預留 16 GB 與 31 GB
.venv/Scripts/python -m tests.check_long_mix --minutes 60
.venv/Scripts/python -m tests.check_long_mix --minutes 120
```

### 隔離 GPU 實機檢查

本次使用既有公開示範音檔 `docs/demo/before.mp3`。以下從專案根目錄執行，假設 `.venv/gpu` 是已安裝 GPU 套件和測試依賴的獨立環境，兩個測試快取也已有模型。環境變數僅需套用在測試程序。

```powershell
$env:AFIX_PYTHON = (Resolve-Path .venv/gpu/Scripts/python.exe).Path
$env:AFIX_MODELS = (Resolve-Path .venv/ci-models).Path
$env:HF_HOME = (Resolve-Path .venv/hf-cache).Path
$env:HF_HUB_OFFLINE = '1'
& $env:AFIX_PYTHON -m openaudiofix gpu status
& $env:AFIX_PYTHON -m tests.check_gpu --full-chain
npm --prefix web run build
npm --prefix web run e2e:gpu
```

[八步驟整合測試](../tests/check_gpu.py)以 48 kHz 的 10 秒範例和另一份重採樣到 44.1 kHz、加入 60 與 120 Hz 干擾的副本組成雙軌專案。兩軌都經過削波、Glitch、電流嗡聲、嘴音、噴麥、MossFormer2 降噪、齒音、Silero 語音判斷。測試會檢查實際 CPU 與 CUDA 工作紀錄。每軌連續清理兩次後，在同一個資料目錄建立新的 API 實例，核對兩次群組 ZIP 內的檔案內容。若只測降噪和局部試修，可省略 `--full-chain`，這時不需要 Silero。

本機 RTX 5070 Ti 使用 torch 與 torchaudio 2.7.1+cu128、ClearVoice 0.1.2。實測降噪輸出為單聲道 PCM24，共 480,000 幀，局部試修為 96,000 幀。完整鏈獨立執行四次，每次清理前後的 10 個檔案內容逐位元相同。另匯出浮點人聲與移除軌，相加後對照語音步驟的輸入，四次實測的最大絕對誤差均小於 7.5×10⁻⁹，低於測試門檻 2×10⁻⁷。這項比對檢查資料完整性，語音自然度仍需試聽。

[專用 Chromium 測試](../web/e2e-gpu/native.spec.ts) 在新的資料與設定目錄啟動。確認自動辨識、模組頁重新自測、實際 GPU 佇列、播放時間前進、匯出 WAV 標頭及長度。測試不下載或移除套件。這次透過命令列在隔離環境安裝 GPU 套件，沒有從網頁重新下載整套依賴。Docker 維持關閉，私人錄音及遠端 CI 均不在本次本機驗證內。

### 專案列表效能

以 [python -m tests.benchmark_projects](../tests/benchmark_projects.py) 產生暫存 SQLite 與每份專案七個小檔。暖機後各取五次中位數。兩次走訪指總量和各專案分別統計，單次走訪在同一輪完成兩項統計。API 時間含本機 TestClient、查詢、統計與回應序列化。

| 專案數 | 兩次走訪 | 單次走訪 | 列表 API |
|---:|---:|---:|---:|
| 10 | 4.33 ms | 2.47 ms | 5.21 ms |
| 100 | 46.38 ms | 24.38 ms | 30.98 ms |
| 500 | 354.31 ms | 162.30 ms | 201.32 ms |

這是本機 Windows 在其他測試執行中的抽樣。檔案數、目錄層數、資料庫大小及硬碟快取都會影響結果。未量測網路磁碟或大型專案畫面繪製時間。
