# 多人即時像素畫布｜組員 C 交付

組員 C 維護 TCP 協定、共用靜態函式庫與驗收工具。組員 A 提供監聽、fork、共享畫布、跨行程鎖與關機流程。組員 B 負責桌面繪圖、網路執行緒、200 ms 輪詢與 2 秒重連。C 的標頭可直接由兩端引用，無圖形套件依賴。

## 編譯與執行

於 Linux 或 WSL2 的專案根目錄執行。建置需要 C11 編譯器、GNU make、ar 和 POSIX threads。全部驗收工具以 C 實作。Ubuntu 安裝 build-essential 即可。

```sh
make clean && make
make check
make check-server
```

預設建置輸出 libcanvas.a、stress_test 與 server。make check 先以 socketpair 測 C 函式，再以獨立實作封包編解碼與 CRC32 的 C 測試端驗證 TCP 互通性。make check-server 會自動啟動專案的 server，驗證跨行程共享畫布、100 條連線和 SIGINT 關機。手動驗收會寫滿畫布，請用專供測試的伺服器。若使用 8888 埠，可選擇以下其中一種測試。

```sh
# 百連線繪圖與比對
./stress_test 127.0.0.1 8888 100

# 含單格讀寫、錯誤注入、重新連線與百連線驗收
make integration_test
./integration_test --server 127.0.0.1 8888
```

壓測第三個參數可設 1 至 100。每條連線負責一列，寫入 (x+y)%8。所有連線就緒才同步放行，每格等到有效 ACK 才繼續。任一啟動失敗會喚醒等待者。只有全數寫入成功才另開連線取回快照，比對本次負責的列。100 條連線會檢查全部 10,000 格。失敗時程式以非零狀態結束，未讀回時印出 mismatches=unverified。

## 交給 A 和 B 的介面

公開標頭在 common/protocol.h。兩端編譯時加入 -Icommon，連結時將 libcanvas.a 放在呼叫端物件檔之後，再加 -pthread。每條連線由一條執行緒依序操作。不同連線可同時使用函式庫。

- **A 收請求**：對已 accept 的 fd 呼叫 recv_request(fd, &req, &status)。回傳 0 才能使用 req。SET_PIXEL 已驗證 x、y、color，寫入成功後以 send_packet 傳空 ACK。GET_CANVAS 在鎖內複製 10,000 bytes 到 ACK 的 body 並設定 length，解鎖後傳送。若回傳 REJECTED，以 status 傳空 ERROR，跳過畫布更新。其他負值關閉連線。閒置連線若需長時間保留，可先用 poll 等可讀再呼叫 recv_request。
- **B 畫一格**：connect_server 接受數字 IPv4 和埠，成功時回傳 fd。send_set_pixel(fd, x, y, color) 等待空 ACK。send_get_canvas(fd, canvas) 只在完整驗證後更新 uint8_t canvas[100][100]。用 canvas[y][x] 讀色號。
- **重連**：遇到逾時、斷線、I/O 錯誤或損壞回應，由 B 呼叫 disconnect_server，暫停繪圖，每 2 秒嘗試重連，讀回完整畫布後再開放操作。已送出但未確認的寫入可能已生效，避免自動重送。
- **錯誤資訊**：IO_ERROR=-1、TIMEOUT=-2、CLOSED=-3、BAD_FRAME=-4、REJECTED=-5。收到有效 ERROR 時，可在同一執行緒讀取 canvas_last_status()。本地座標或色號無效時，send_set_pixel 直接回傳 BAD_FRAME。

## 線上封包

| 位移 | 欄位 | 規則 |
|---|---|---|
| 0–1 | Magic | 50 43 |
| 2 | OpCode | 1 SET_PIXEL、2 GET_CANVAS、3 ACK、4 ERROR |
| 3 | Status | 請求及 ACK 為 0。ERROR 的 1 代表 CRC，2 代表參數 |
| 4–7 | Length | 大端序，僅計 body，最多 10,000 bytes |
| 8–11 | CRC32 | 大端序，涵蓋前 8 bytes，接著計算 body |
| 12 起 | Body | SET_PIXEL 為 x、y、color。GET_CANVAS 與 ERROR 為空。ACK 依請求為空或整張畫布 |

色號 0 至 7 依序為白、黑、紅、橘、黃、綠、藍、紫。座標從左上角 (0,0) 到右下角 (99,99)，快照索引為 y×100+x。以下是兩個完整的十六進位封包。

```text
SET_PIXEL (2,3) 藍色   50 43 01 00 00 00 00 03 A2 B0 49 5E 02 03 06
GET_CANVAS             50 43 02 00 00 00 00 00 08 2F E2 40
```

CRC-32/ISO-HDLC 使用反射多項式 0xEDB88320，初值及最終 XOR 皆為 0xFFFFFFFF。「123456789」得到 0xCBF43926。逐欄編碼可避免 C 結構填充影響線上資料。長度與 magic 在讀取 body 前先驗證，CRC 可檢出封包內容與標頭欄位的意外變動。

TCP 可能分段或合併資料。函式庫循環收發，容許短讀寫與 EINTR，以 MSG_NOSIGNAL 處理對端關閉時的寫入。連線或整次繪圖請求各自使用 CLOCK_MONOTONIC 的 3 秒期限，傳送、接收標頭與 body 共用剩餘時間，可避免每次收到少量資料就延長等待。

## 驗收紀錄

以下是移植成 C 前的 WSL2 Ubuntu 22.04 驗收紀錄，對象為當時的本機獨立測試端。百連線結果為 100/100 連線、10,000/10,000 ACK、0 失敗、0 逾時、0 錯格。耗時 1.3570 秒，吞吐量 7,369.1 格/秒，p50 為 9.583 ms，p95 為 24.357 ms。吞吐量從同步放行算至最後有效 ACK，延遲採每次成功寫入的請求至 ACK 時間，以最近秩計算百分位數。實際數字會隨硬體與排程變動。

![WSL 測試輸出，含斷線重連、全畫布比對與延遲統計](test/acceptance.png)

| 驗收情境 | 本次結果 |
|---|---|
| CRC 向量、錯誤碼、損壞 magic 與過長 body 宣告 | 通過 |
| 拆開標頭、兩個封包連續到達、單格寫入後讀回 | 通過 |
| 錯誤 CRC、越界座標 | 各收到對應 ERROR，整張畫布維持原值 |
| 對端無回應、緩慢分段回應 | 逾時且呼叫端畫布維持原值，分段回應測得 3.000 秒 |
| 對端已關閉 | 回傳 CLOSED，程序持續執行 |
| 主動斷線後重新連線 | 重新取得與斷線前相同的完整畫布 |

正式小組展示時，需以 A 的伺服器重跑上述整合指令，另由 B 展示兩人同畫、斷線期間另一人繼續更新及 GUI 重連後的同步畫面。以 make check-server 重現專案伺服器的命令列驗收。
