# Display Plus Remote

**BLUETTI Tab5 コントローラー（「Display Plus」）用の Wi-Fi リモコン**（M5Stack CoreS3）

ポータブル電源に直接つなぐのではなく、**Tab5 と同じ Wi-Fi につないで、Tab5 の HTTP API を叩く**子機（リモコン）です。手元の CoreS3 から号機切替と AC / DC / LED のオンオフができます。

---

## できること

- **号機切替**（NEXT UNIT）… Tab5 の表示対象号機を次へ
- **AC オン／オフ**
- **DC オン／オフ**（オフは安全のため Tab5 側で確認付き送信）
- **LED オン／オフ**（本体内蔵ライト）
- 現在の号機・機種名・残量（SOC）・接続状態・AC/DC 状態を表示

Tab5 側の改造は不要です（既存の `/api/*` をそのまま利用）。

## 仕組み

```
CoreS3 (このリモコン)  ──Wi-Fi/HTTP──▶  Tab5 "Display Plus"  ──BLE──▶  号機1〜8
```

- Tab5 の自動発見：まず mDNS（`bluetti.local`）、通らなければ同じサブネットを
  スキャンして `/api/status` に応答するホストを探す（iPhone テザリングなど
  mDNS が通らない環境でも繋がる）
- ボタン操作を `GET /api/next` `/api/ac` `/api/dc` `/api/led` で送信
- `GET /api/status`（JSON）を約1.5秒ごとに取得して状態表示
- UI は Tab5 風のサイバー配色＋2×2（田の字）ボタン

## 初回セットアップ（Wi-Fi）

1. 電源を入れると CoreS3 が Wi-Fi アクセスポイント **`DisplayPlus-Remote`** を立ち上げます
2. スマホをその Wi-Fi に接続 → 自動で設定画面が開きます
3. 自宅などの Wi-Fi（Tab5 と同じネットワーク）を選び、パスワードを入力
4. 保存されると自動で接続し、Tab5 を探し始めます

Wi-Fi を変更したいとき：**画面上部のタイトルバーを2秒長押し** → 設定をクリアして再度ポータルが開きます。

## ビルド

PlatformIO（`platformio.ini` は M5Stack CoreS3 用）。

```
pio run -t upload
pio device monitor
```

依存ライブラリ：`M5Unified` / `tzapu/WiFiManager` / `bblanchon/ArduinoJson`

## 関連

- Tab5 本体側（ハブ）：`xcygnus764/Bluetti-Tab5`
- CoreS3 直接接続版（旧・単体コントローラー）：`xcygnus764/bluetti-cores3`

## ライセンス

MIT
