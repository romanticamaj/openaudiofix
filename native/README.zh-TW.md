# OpenAudioFix Voice 0.1.0

[English](README.md) · [四組共用預設](presets/) · [訊號處理程式](dsp/VoiceProcessor.cpp)

在單聲道或立體聲人聲軌上即時減輕電流嗡聲、噴麥和齒音。外掛與網頁版共用同一個儲存庫和預設格式。播放時完全在 DAW 內執行，不必啟動 Python、伺服器、顯示卡服務或 Docker。**[下載 Windows x64 VST3](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0)**，這是未簽章的測試版。

![OpenAudioFix Voice 繁中介面，A 組啟用 60 Hz 及其諧波，噴麥 55%，齒音 45%](../docs/screenshots/voice-zh-TW.png)

## 在 Windows x64 試用

1. 從[發行頁面](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0)下載 `OpenAudioFix-Voice-0.1.0-Windows-x64.zip`，可用旁邊的 `.sha256` 檔核對。解壓縮後關閉 DAW，將**整個** `OpenAudioFix Voice.vst3` 資料夾放到 `%LOCALAPPDATA%\Programs\Common\VST3`。若 DAW 不掃描該處，可把它加入掃描路徑，或改用 `C:\Program Files\Common Files\VST3`。只保留一份。請先備份同名版本。[VST3 標準位置](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Locations+Format/Plugin+Locations.html)
2. 開啟 DAW 並重新掃描 VST3，在人聲音軌插入 **OpenAudioFix Voice**。若顯示缺少 `MSVCP140` 或 `VCRUNTIME140`，參閱 [Microsoft Visual C++ x64 執行階段](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170)。
3. 按右上角「繁中」，從「預設 → 口白」開始。初次載入保留原音，必須開啟一項處理才有差異。
4. 從 A 開始調整。按 **A → B** 會以目前修復和混合比例覆寫 B。切換到 B 微調，再按 A 或 B 比較同一句話。切換會通知 DAW，錄製自動化時請留意寫入模式。
5. 「差異音」只播放被改動的部分。如果能聽清整個字，試著降低對應強度。「旁路」優先播放原音。正式匯出前請將這兩項關閉。
6. 移除時先關閉 DAW，再移除先前複製的外掛資料夾。重新開啟引用此外掛的舊專案時仍需相同外掛。

## 調整聲音

| 控制項 | 建議用法 |
|---|---|
| 電流嗡聲 | 選 50 Hz 或 60 Hz。從 1× 開始，仍有倍頻再逐步增加。4× 處理基頻及其第 2、3、4 倍頻，最多 8×。固定頻率也可能削弱低音或音樂，建議先聽差異音。 |
| 噴麥 | 低頻短暫變強時才動作。若低音音節或鼓聲失去厚度，降低強度。 |
| 齒音 | 用「輕度」開始。若「絲」「是」等變得含糊，降低強度。取樣率低於 12 kHz 時停用。 |
| 混合 | 0% 為原音，100% 為完整處理。差異音等於原音減去目前混合結果。整條鏈完全無效時，差異音會是靜音。 |
| 輸入與輸出 | 顯示兩個聲道中的最大取樣峰值，以 dBFS 計。完成混音後另行檢查整體響度與真峰值。 |

「輕度」與「較強」分別是 35% 與 70%。預設的「口白」使用噴麥 55%、齒音 45%。人聲加 50 / 60 Hz 會再開啟 85% 嗡聲抑制、4×。齒音預設只開 35% 齒音處理。

**宿主的八項自動化參數**為 Mains、Harmonics、Hum reduction、Plosives、Sibilance、Mix、Difference、Bypass。參數變化有約 10 ms 平滑過渡。兩組濾波器會保持運作，以便切換電源頻率。外掛回報新增延遲 0 個樣本，聲卡與 DAW 緩衝延遲另計。若嗡聲突然中斷，濾波器需要時間衰減。外掛向宿主回報 4 秒尾音，DAW 的自動尾音選項可能把這段時間算進成品長度。偵測器需要累積訊號，無法預先消除每個瞬間的開頭。

## 設定怎麼交換

| 保存方式 | 包含的內容 |
|---|---|
| DAW 專案或完整 VST3 預設 | 八個參數、介面語言、A／B 目前選擇、另一組的修復與混合比例。旁路與差異音由兩組共用。 |
| 外掛「預設 → 匯出 JSON」 | 目前這組的修復設定。檔名會成為預設名稱。副檔名必須是 `.json`。請先開啟修復。 |
| 網頁或 CLI 的 JSON | 只接受 `hum`、`plosive`、`sibilance` 的 v1 設定。嗡聲必須明選 `"50"` 或 `"60"`。匯入後混合設為 100%，離開旁路和差異音模式。另一組設定保持原樣。 |
| 選用的 `.RfxChain` | 在 REAPER 的 FX 視窗載入效果鏈，請先確認已安裝本版 Windows x64 外掛。效果鏈本身不含外掛程式。 |

可直接在網頁和外掛載入 [60 Hz 範例](presets/voice-60-hz.json)。JSON 採 UTF-8，上限 64 KiB。頻率自動偵測、額外模組、錯誤值或損壞資料會讓整次匯入失敗，現有設定會保留。即時演算法與離線版的分析視窗、增益曲線不同，使用相同數值仍可能聽到差別。削波、掉樣本、嘴音、GPU 背景修復和語音分析仍在離線版執行。

## 從儲存庫根目錄建置

使用 CMake 3.22 以上、C++17 編譯器和 C 編譯器。Windows 可用 Visual Studio 2022 的「使用 C++ 的桌面開發」和 x64 開發命令列。第一次建置完整外掛會下載並核對 JUCE 9.0.7。本機測試 ZIP 會直接使用 Source/vendor 內的壓縮檔。若另有解壓的原始碼，設定 `-DFETCHCONTENT_SOURCE_DIR_JUCE:PATH=<JUCE 原始碼絕對路徑>`。這些指令不會安裝外掛。

```sh
cmake --preset native
cmake --build --preset native --parallel 2
ctest --preset native
```

Windows 結果位於 `build/native/native/plugin/OpenAudioFixPlugin_artefacts/Release/VST3/OpenAudioFix Voice.vst3`。macOS 另有 AU 建置目標。這次實機驗證範圍是 Windows x64 VST3。Linux 的 X11、字型和圖形依賴請見 [JUCE 清單](https://github.com/juce-framework/JUCE/blob/9.0.7/docs/Linux%20Dependencies.md)。無顯示器環境可用 `xvfb-run -a ctest --preset native`。

```sh
cmake --preset dsp
cmake --build --preset dsp --parallel 2
ctest --preset dsp
```

`dsp` 只建置獨立 C++ 訊號處理核心與測試，不下載 JUCE。完整建置預設有八項測試，包含中文路徑與實際尾音長度。在完整儲存庫內加上 `cmake --preset native -DAFIX_TEST_PYTHON:FILEPATH=<已安裝核心依賴的 Python 絕對路徑>`，可增加第九項 JSON 往返測試。原生宿主只載入本次建置的 bundle。額外的聽感測試、效果鏈產生方式及本機打包指令見 [英文建置說明](README.md#optional-windows-qa)。

## 授權與分發

專案自行撰寫的程式沿用 [MIT](../LICENSE)。JUCE 模組可依 [AGPLv3 或 JUCE 商業授權](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md) 使用。這份本機測試組合採 AGPLv3 路徑，封裝含原始碼、建置指令及相依授權。對外分發前請核對 [GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html)、[JUCE 9 EULA](https://juce.com/legal/juce-9-licence/) 和 [VST3 SDK 授權](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html)。[發行頁面](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0)上的 Windows x64 ZIP 就是這份 AGPLv3 組合，附對應的原始碼，未簽章。
