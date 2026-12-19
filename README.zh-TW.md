<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>在自己的電腦上，救回毀掉的錄音。</strong><br>
  重建削波峰值、修復掉樣本，也能選用降噪與語音區間保留。</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>試聽示範</strong></a> ·
    <a href="#快速開始">快速開始</a> ·
    <a href="docs/how-it-works.md">運作原理（英文）</a> ·
    <a href="README.md">English</a>
  </p>
</div>

<a href="https://romanticamaj.github.io/openaudiofix/"><img src="docs/screenshots/results.png" alt="OpenAudioFix 修復結果畫面：波形標出每一處修復，下方是頻譜圖，右側是修復清單"></a>

## 為什麼用 OpenAudioFix

錄到最好的一段，回頭才發現爆音，或是錄音介面掉樣本留下的噠噠聲。多數工具的做法是把整個檔案重新生成一次。削波與 Glitch 修復在匯出前會保留修復區間外的樣本。

- **局部修復。** 示範片段裡，94.5% 的樣本和原始錄音完全相同。
- **每一處修復都看得到。** 每筆修復都列出來，也標在波形上。同一個字可以在原檔、每個步驟之後的結果，以及「差異音」之間切換比對。
- **為 podcast 設計。** 一人一支麥克風分軌錄音？把所有音軌一起拖進來：一組修復設定套用全部，一次匯出，每軌保留各自原長，分別計算增益。已對齊的錄音能保持對齊。
- **音檔留在你手上。** 本機架設時，瀏覽器將檔案送至你電腦上的伺服器，不需雲端帳號。

<img src="docs/assets/peaks.svg" alt="真實錄音的 18 毫秒：修復前峰值被切平，修復後峰值重建。">

**[實際聽聽看 →](https://romanticamaj.github.io/openaudiofix/)** 十秒的真實錄音，裡面有 228 處削波和 3 處掉樣本。播放中可以直接切換修復前、修復後和被拿掉的聲音。

## 能修什麼

| 模組 | 修復內容 | 需要 |
|---|---|---|
| **削波修復** | 輸入音量過大被切平的峰值 | CPU |
| **Glitch 修復** | 錄音介面緩衝掉樣本造成的噠噠聲和跳音 | CPU |
| **只留人聲** | 去掉 podcast 音軌裡的敲擊、音樂和空白，被去掉的部分另存一軌 | CPU |
| **背景修復** | 用 MossFormer2 去除雜音和空間聲 | NVIDIA GPU，選用 |

## 匯出時會改動哪些聲音

標準整數 PCM WAV（格式碼 1、16/24/32 位元）在零增益且成功進行位元組修補時，修復區間外的原始資料會保留。實際寫檔結果會顯示在匯出視窗。全段處理、改變增益或格式轉換可能影響整份音訊。浮點 WAV 能保留超過 0 dBFS 的峰值，高精度來源轉換後可能有捨入差異。差異音另調試聽增益。人聲與移除軌相加對應到語音步驟的輸入，受匯出增益與量化精度影響。

## 快速開始

要使用本次原始碼的最新功能，可執行 `docker compose up --build`。下方是已發行的基準版本。

用 Docker 啟動，然後打開 <http://127.0.0.1:8765/>：

```bash
docker run -p 127.0.0.1:8765:8765 -v openaudiofix-data:/data ghcr.io/romanticamaj/openaudiofix:0.2.0
```

丟進檔案，選要修的項目，試聽，匯出。ffmpeg 讀得了的格式都能用，匯出是 WAV。

有 NVIDIA GPU、不用 Docker、命令列的用法，請看[英文版 README](README.md#quick-start)。

## 參與貢獻

回報問題時附上一小段音檔最有幫助。歡迎新增修復模組和介面語言，請看 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 授權

[MIT](LICENSE)。第三方元件列在 [THIRD_PARTY.md](THIRD_PARTY.md)。
