# OpenAudioFix 版本驗收

執行完整公開套件（含長時間測試）時使用已安裝開發及伺服器依賴的 Python，先在 web 執行 npm ci，並安裝相符的 Chromium。

```powershell
.venv/Scripts/python tests/check_all.py --full
```

整套包含 TypeScript、Vitest、正式建置、Chromium、Python。Docker 與私人素材另列。所有專案都使用隔離測試目錄，清理與刪除測試不可指向正式工作資料。公開的語音鏈測試使用可重現的能量偵測替身。若 AFIX_MODELS 內有雜湊符合版本的 Silero，再跑真實錄音整合測試。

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

## 0.5.0　進階處理驗收設計

| 情境 | 驗收條件 |
|---|---|
| 多軌時間軸 | 已知起點偏移、不同時鐘漂移、不同取樣率、正負位移和無共同訊號。預覽及輸出使用相同時間基準 |
| 混聽 | 單獨聽、靜音、音量、混音與分軌輸出。輸出不影響原分軌，峰值和最終長度有測試 |
| 串音 | 同一人被兩麥收錄時降低弱軌漏音。兩人同時發聲須保留各自聲音，訊號不足時不得整段靜音 |
| 電流聲 | 50 Hz、60 Hz 與諧波，乾淨對照、持續低音、短檔、不同取樣率和強度 |
| 嘴音、噴麥與齒音 | 每種都要有陽性、陰性、強度和旁通案例。確認局部修改有紀錄，保護未標記樣本、聲道、長度與有限數值 |
