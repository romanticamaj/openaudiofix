# OpenAudioFix Voice 1.0.1

[English](README.md) · [四組共用預設](presets/) · [即時訊號處理](dsp/VoiceProcessor.cpp) · [修復核心](core/)

給單聲道或立體聲人聲軌用的外掛，支援 Windows 與 macOS，有兩種模式。

- **即時**：邊播放邊減輕電流嗡聲、噴麥和齒音，不增加延遲。
- **完整**：在 DAW 裡執行離線版的修復項目，結果與離線版相同。包含削波修復、Glitch 修復、電流嗡聲（可自動偵測頻率）、嘴音、噴麥、背景修復、齒音，以及只保留人聲。

不需要 Python、伺服器、網路、顯示卡或 Docker。**[到發行頁面下載](https://github.com/romanticamaj/openaudiofix/releases)**：Windows x64 提供 VST3，macOS 11 以上（Apple 晶片與 Intel）提供 VST3 與 Audio Unit。

![OpenAudioFix Voice 完整模式，已有一段修復結果](../docs/screenshots/voice-full-zh-TW.png)

## 安裝

**使用安裝程式。** 先關閉 DAW，Windows 執行 `OpenAudioFix-Voice-1.0.1-Windows-x64-Setup.exe`，Mac 開啟 `OpenAudioFix-Voice-1.0.1-macOS-universal.pkg`。它會為這台電腦的所有使用者安裝外掛，並一併安裝[背景修復的模型檔](#背景修復的模型檔)（可取消勾選）。Windows 可從「已安裝的應用程式」解除安裝。每個下載檔旁邊都有 `.sha256` 檔可以核對。未簽章的安裝程式會讓 Windows SmartScreen 或 macOS 先詢問才執行，發行說明會標示該版是否已簽章。

| 安裝內容 | Windows | macOS |
|---|---|---|
| VST3 | `C:\Program Files\Common Files\VST3` | `/Library/Audio/Plug-Ins/VST3` |
| Audio Unit | | `/Library/Audio/Plug-Ins/Components` |
| 模型 | `%ProgramData%\OpenAudioFix\Voice\models` | `/Library/Application Support/OpenAudioFix/Voice/models` |
| 說明、授權文件、預設 | `C:\Program Files\OpenAudioFix Voice` | `/Library/Application Support/OpenAudioFix/Voice` |

下面的 ZIP 只有外掛本身和原始碼，供手動安裝。

**Windows x64 手動安裝。** 下載 `OpenAudioFix-Voice-1.0.1-Windows-x64.zip`，可用旁邊的 `.sha256` 檔核對。解壓縮後關閉 DAW，將**整個** `OpenAudioFix Voice.vst3` 資料夾放到 `C:\Program Files\Common Files\VST3`，或放到 `%LOCALAPPDATA%\Programs\Common\VST3` 並把該處加入 DAW 的掃描路徑。只保留一份。若顯示缺少 `MSVCP140` 或 `VCRUNTIME140`，請安裝 [Microsoft Visual C++ x64 執行階段](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170)。

**macOS 手動安裝。** 下載 `OpenAudioFix-Voice-1.0.1-macOS-universal.zip`。將 `OpenAudioFix Voice.vst3` 複製到 `~/Library/Audio/Plug-Ins/VST3`，將 `OpenAudioFix Voice.component` 複製到 `~/Library/Audio/Plug-Ins/Components`。未經 Apple 公證的封裝從網路下載後會被 macOS 擋下。發行說明會標示該版是否已公證。若未公證，請在「終端機」移除隔離標記後重新掃描：

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"OpenAudioFix Voice.vst3"
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/"OpenAudioFix Voice.component"
```

重新掃描外掛，在人聲音軌插入 **OpenAudioFix Voice**，按右上角「繁中」切換語言。初次載入保留原音。移除時先關閉 DAW，再刪除先前複製的外掛。引用此外掛的專案仍需要它。

## 即時模式

![OpenAudioFix Voice 即時模式，A 組啟用 60 Hz 及其諧波，噴麥 55%，齒音 45%](../docs/screenshots/voice-zh-TW.png)

1. 從「預設 → 口白」開始。有穩定的電流聲時，改用 50 或 60 Hz 的起始設定，再調整諧波數。留意低音是否受影響。
2. 按 **A → B** 會以目前修復和混合比例覆寫 B。切換到 B 微調，再按 A 或 B 比較同一句話。切換會通知 DAW，錄製自動化時請留意寫入模式。
3. 「差異音」只播放被改動的部分。如果能聽清整個字，試著降低強度。「旁路」優先播放原音。正式匯出前請將這兩項關閉。

| 控制項 | 建議用法 |
|---|---|
| 電流嗡聲 | 選 50 Hz 或 60 Hz。從 1× 開始，仍有倍頻再逐步增加，最多 8×。固定頻率也可能削弱低音或音樂，建議先聽差異音。 |
| 噴麥 | 低頻短暫變強時才動作。若低音音節或鼓聲失去厚度，降低強度。「輕度」是 35%，「較強」是 70%。 |
| 齒音 | 用「輕度」開始。若「絲」「是」等變得含糊，降低強度。取樣率低於 12 kHz 時停用。 |
| 混合、差異音、旁路 | 0% 為原音，100% 為完整處理。差異音等於原音減去目前混合結果。兩種模式共用這三項。 |

輸入與輸出表顯示各聲道的最大取樣峰值（dBFS）。完成混音後請另行檢查整體響度與真峰值。外掛回報新增延遲 0 個樣本，並回報 4 秒尾音，供穩定嗡聲停止後的濾波器衰減。參數變化有約 10 ms 的平滑過渡。即時偵測只能看過去的訊號，可能漏掉短促事件的開頭，結果也和離線版不同。需要一致的結果時請用完整模式。

## 完整模式

離線修復會前後來回分析整段錄音。外掛只能在 DAW 播放時拿到聲音，所以完整模式分兩次進行。

1. 按「完整」，選擇修復項目。每一項的設定與網頁版相同。
2. 按「擷取」，把要修的段落從頭到尾播放一次，然後停止播放，或按「停止並修復」。擷取的是送進外掛的聲音，也就是音軌上排在它前面的外掛處理後的結果。
3. 修復在背景執行並顯示進度。離線匯出（bounce）時同樣可以擷取，速度跟著 DAW 的算圖速度。
4. 之後播放這個段落，就會以修復結果取代，不受緩衝大小和播放起點影響。擷取範圍以外，以及修復沒有改動的地方，音軌原樣通過。

「重新修復」會用目前設定重新處理已擷取的聲音。「清除」會移除修復結果。摘要會列出每一項修復處理了幾處。

| 修復 | 設定 | 說明 |
|---|---|---|
| 削波修復 | 開或關 | 重建因輸入增益太大而被削平的波峰。修復後峰值可能超過 0 dBFS。 |
| Glitch 修復 | 開或關 | 修復掉樣本造成的小爆音和跳音。 |
| 電流嗡聲 | 關閉、自動、50 Hz、60 Hz。諧波 1 到 8。衰減量 0 到 100%。 | 「自動」從擷取的聲音找出頻率。找不到穩定嗡聲時不會處理。 |
| 嘴音、噴麥、齒音 | 0 到 100%，0% 為關閉。 | 與網頁版相同的偵測方式，會同時參考前後的聲音。 |
| 背景修復 | 開或關 | 用 MossFormer2 語音模型去除持續的背景噪音。以處理器運算，不需要顯示卡，但需要另外安裝[模型檔](#背景修復的模型檔)。 |
| 只保留人聲 | 關閉、低、中、高靈敏度。前後保留時間、最短間隔。 | 把人聲之間的聲音淡出。用差異音可以聽到被移除的部分。 |

使用時請留意：

- **結果與離線版一致。** DAW 以 32 位元樣本運作，所以比對以此為準。每次修改都會由[一致性檢查](#一致性檢查)把關。
- **背景修復的一致程度，等同離線版與它自己的一致程度。** 這個模型每次執行都會在輸入加上少量隨機雜訊，所以離線版每次的結果本來就略有不同，以示範錄音來說約比訊號低 58 dB。外掛與離線版的差異不超過這個範圍。外掛使用固定的雜訊，所以同一段擷取重新修復會得到完全相同的樣本。
- **修復結果只對應擷取當時的聲音。** 音軌內容改了，或排在 Voice 前面的外掛改了，狀態列會提示音軌與擷取時不同，這時請重新擷取。取樣率或聲道數改變時也一樣。
- **修復結果存在這台電腦上。** DAW 專案只記住用的是哪一份。外掛只儲存被修復改動的樣本，Windows 放在 `%APPDATA%\OpenAudioFix\Voice\takes`，macOS 放在 `~/Library/Application Support/OpenAudioFix/Voice/takes`。專案搬到另一台電腦後請重新擷取。已儲存的專案用過的修復結果，外掛不會自行刪除。確定相關專案都不再需要後，可以自己清空這個資料夾。
- **必須一次連續播完。** 循環、跳轉或停止都會結束擷取。48 kHz 下單聲道最多擷取 30 分鐘，立體聲 15 分鐘。超過的部分不會修復，維持原音。
- **混合、差異音和旁路同樣作用在修復結果上。** 混合 100% 時直接播放儲存的樣本。
- **背景修復需要時間和空間。** 在桌上型電腦的處理器上，所需時間大約等於段落長度。它會改動每一個樣本，所以修復結果包含整段擷取，48 kHz 單聲道每分鐘約 11 MB。

### 背景修復的模型檔

背景修復的模型是 228 MB 的檔案，放進每一份外掛太大。沒有它，其他功能都能正常使用。取得方式有三種：

- **安裝程式**會替這台電腦的所有使用者把它放好。
- 完整模式「背景修復」那一列的**「下載模型」**按鈕，會從本專案的發行頁面下載（206 MB）到你自己的資料夾。外掛只有在你按下這個按鈕時才會連上網路。該列會顯示進度，同一個按鈕可以取消。若 DAW 不允許外掛連線，下載會失敗，請改用另外兩種方式。
- **手動放置**，適合不上網的電腦：從[發行頁面](https://github.com/romanticamaj/openaudiofix/releases)下載 `OpenAudioFix-Voice-background-repair-model.zip` 並解壓縮，把 `mossformer2_se_48k.onnx` 放進「模型資料夾」按鈕開啟的資料夾。

外掛依下列順序尋找，使用最先找到的模型。新放進去的檔案一秒內就會被偵測到，該列會顯示「模型已安裝」。

| | Windows | macOS |
|---|---|---|
| 1. 環境變數 `AFIX_VOICE_MODEL` 指定的檔案 | | |
| 2. 你自己的資料夾 | `%APPDATA%\OpenAudioFix\Voice\models` | `~/Library/Application Support/OpenAudioFix/Voice/models` |
| 3. 所有使用者共用的資料夾 | `%ProgramData%\OpenAudioFix\Voice\models` | `/Library/Application Support/OpenAudioFix/Voice/models` |

第 2、3 個資料夾裡的檔案必須是發布的那一份模型才會被載入：大小正確，SHA-256 也與外掛建置時記錄的相同。下載不完整或內容被改動的檔案會顯示「重新下載」，不會被載入。用環境變數 `AFIX_VOICE_MODEL` 指定的檔案則照原樣使用，自己匯出的模型就是這樣使用的。

這個檔案是官方 [MossFormer2_SE_48K](https://huggingface.co/alibabasglab/MossFormer2_SE_48K) 權重（Apache-2.0）轉成的 ONNX 格式。想自己產生的話，用已安裝網頁版背景修復模組和 `onnx` 套件的 Python 執行 [`export_denoise_model.py`](tools/export_denoise_model.py)。外掛以內建的 [ONNX Runtime](https://onnxruntime.ai) 1.20.1 執行模型，在 Mac 上需要 macOS 13.3 以上。

宿主可以自動化 **Full repair**（模式）與 **Capture**。**Repair status** 與 **Repair progress** 為唯讀。各修復項目也是參數，會隨專案儲存，但不開放自動化：播放途中改動它們並不會改變已經產生的修復結果。

## 設定怎麼交換

| 保存方式 | 包含的內容 |
|---|---|
| DAW 專案或完整 VST3 預設 | 兩種模式的所有參數、介面語言、A／B 目前選擇、另一組的修復與混合比例，以及完整模式使用的修復結果。0.1.0 儲存的專案會以即時模式開啟，設定不變。 |
| 外掛「預設 → 匯出 JSON」 | 目前模式的修復設定。檔名會成為預設名稱。副檔名必須是 `.json`。請先開啟至少一項修復。 |
| 外掛「預設 → 匯入 JSON」 | UTF-8、v1 格式，上限 64 KiB。即時模式接受 `hum`（須明選 `"50"` 或 `"60"`）、`plosive`、`sibilance`。完整模式接受網頁版的所有模組。匯入失敗時現有設定不變。 |
| 選用的 `.RfxChain` | 在 REAPER 的 FX 視窗載入效果鏈，請先確認已安裝 Windows x64 版外掛。效果鏈本身不含外掛程式。 |

[四組範例](presets/)在兩種模式、網頁版和 CLI 都能載入。

## 從儲存庫根目錄建置

使用 CMake 3.22 以上與 C、C++17 編譯器：Windows 用 Visual Studio 2022 的「使用 C++ 的桌面開發」，macOS 用 Xcode 命令列工具。第一次建置完整外掛會下載並核對 JUCE 9.0.7。發行 ZIP 會直接使用 Source/vendor 內的壓縮檔。若另有解壓的原始碼，設定 `-DFETCHCONTENT_SOURCE_DIR_JUCE:PATH=<JUCE 原始碼絕對路徑>`。這些指令不會安裝外掛。

```sh
cmake --preset native
cmake --build --preset native --parallel 2
ctest --preset native
```

成品位於 `build/native/native/plugin/OpenAudioFixPlugin_artefacts/Release/` 下的 `VST3/`，macOS 另有 `AU/`。要建出發行用的 macOS 通用二進位檔，請在設定前於環境變數指定 `CMAKE_OSX_ARCHITECTURES="arm64;x86_64"` 與 `MACOSX_DEPLOYMENT_TARGET=11.0`。Linux 可建置 VST3 供測試，相依套件見 [JUCE 清單](https://github.com/juce-framework/JUCE/blob/9.0.7/docs/Linux%20Dependencies.md)，無顯示器環境可用 `xvfb-run -a ctest --preset native`。

修復核心和即時訊號處理可以單獨建置，不需要 JUCE 或網路：

```sh
cmake --preset dsp
cmake --build --preset dsp --parallel 2
ctest --preset dsp
```

完整建置有十一項測試，涵蓋即時訊號處理、透過獨立 VST3 宿主執行兩種模式、本版與前一版的專案狀態、兩種語言與三種尺寸的介面，以及中文路徑。在設定指令加上 `-DAFIX_TEST_PYTHON:FILEPATH=<Python 絕對路徑>`，會多一項與離線版交換預設的測試。測試產生的修復結果寫在建置資料夾，不會寫進你自己的資料夾。

## 一致性檢查

[`native/core`](core/) 是離線版修復模組的 C++17 移植。Python 版仍是基準。[`tests/parity`](../tests/parity/) 是確保兩邊一致的 gate，任何一邊的修改都要先通過才能合併。

```sh
python -m pytest tests/parity -q                                      # 公開音檔
AFIX_PRIVATE_AUDIO=<放 WAV 的資料夾> python -m pytest tests/parity -m private -q
python tests/check_all.py --native                                    # 全部檢查，且 gate 不得略過
```

- **核心。** [`test_core_parity.py`](../tests/parity/test_core_parity.py) 讓每段錄音分別通過兩個引擎，涵蓋每個模組、共用預設，以及所有模組串在一起。修復清單必須完全相同，每個樣本的誤差必須在 [`corpus.py`](../tests/parity/corpus.py) 為該模組訂的容許值以內，基準沒有改動的樣本必須逐位元相同。
- **外掛。** [`test_plugin_parity.py`](../tests/parity/test_plugin_parity.py) 用測試宿主載入建好的 VST3，擷取錄音、等待修復，再以不同的緩衝大小、時間軸位置和重新載入專案的方式播放。輸出必須等於 Python 結果轉成 32 位元樣本後的值。
- **背景修復。** [`test_denoise_parity.py`](../tests/parity/test_denoise_parity.py) 需要模型檔，以及裝有網頁版背景修復模組的 Python，分別由 `AFIX_DENOISE_MODEL` 和 `AFIX_DENOISE_PYTHON` 指定。基準本身無法重現，所以有兩項檢查：兩邊都關閉模型的隨機雜訊時，結果必須在固定容許值內；開啟時，移植結果與一次基準執行的差異，不得超過兩次基準執行彼此差異的兩倍。設定 `AFIX_REQUIRE_DENOISE=1` 後，略過會算失敗。
- **音檔。** 公開案例包含示範錄音、合成的瑕疵，以及 16、44.1、48、96 kHz 的長段錄音。你自己的錄音透過 `AFIX_PRIVATE_AUDIO` 加入檢查，只在原地讀取，不會被複製或提交。
- **真實宿主。** 完整模式需要有走帶控制的宿主。JUCE 的 AudioPluginHost 沒有播放鍵，外掛在裡面可以載入、也找得到已安裝的模型，但按下擷取後會停在「等待播放」。[`reaper_full.py`](tests/reaper_full.py) 產生一支 REAPER 腳本：播放公開測試音檔一次、等待修復、再輸出，接著用核心引擎處理同一段擷取範圍並逐樣本比對。Windows 11、REAPER 7.74 搭配 1.0.1 安裝檔的結果完全相同。這項檢查要手動啟動 REAPER，不在 CI 內。
- **CI。** [native 工作流程](../.github/workflows/native.yml)在 Windows、macOS 和 Linux 執行這個 gate。設定 `AFIX_REQUIRE_NATIVE=1` 後，缺少建置成品會算失敗，不會略過。macOS 另外檢查兩種架構、以 Apple 的 `auval` 驗證 Audio Unit，並在 Rosetta 下執行 Intel 版本。

移植結果更接近時，請調小容許值。不可為了讓失敗的檢查通過而放寬。新增模組時，要在音檔集中加入會讓它實際動作的案例，並通過兩項測試，才算完成。

額外的聽感測試、效果鏈產生方式、打包與發行流程見[英文說明](README.md#optional-windows-qa)。

## 授權與分發

專案自行撰寫的程式沿用 [MIT](../LICENSE)。JUCE 模組可依 [AGPLv3 或 JUCE 商業授權](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md) 使用。發行的外掛採 AGPLv3，封裝內含原生原始碼、建置指令、JUCE 原始碼壓縮檔及各項授權文件。修復核心使用了其他專案的程式碼，各依其授權，清單見 [THIRD_PARTY.md](../THIRD_PARTY.md)，授權全文在 [`core/third_party`](core/third_party/)。自行分發建置成品前，請核對 [GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html)、[JUCE 9 EULA](https://juce.com/legal/juce-9-licence/) 和 [VST3 SDK 授權](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html)。
