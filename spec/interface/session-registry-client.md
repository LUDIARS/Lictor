# セッションの登録先

Lictor は、起動したセッションを Concordia に登録する。C++ 版では、登録と、そのセッションについてのやり取りだけを、同じ PC の別のサービス
(以下「登録先」) へ送れる。**既定では使わない。** `LICTOR_REGISTRY_SERVICE` が無ければ、今までと同じく全部を Concordia へ送る。

実装は [`../../cpp/src/registry/registry_link.cpp`](../../cpp/src/registry/registry_link.cpp) (接続) と
[`../../cpp/src/delivery_channel.cpp`](../../cpp/src/delivery_channel.cpp) (配送)。配る実行ファイルには、まだ接続を入れていない
(`LICTOR_WITH_REGISTRY`、[`../../cpp/README.md`](../../cpp/README.md))。

## 設定

| 変数 | 中身 |
|---|---|
| `LICTOR_REGISTRY_SERVICE` | 登録先のサービスの code。これがあると、登録先を分ける |
| `LICTOR_REGISTRY_LOCAL_NAME` | 登録先の、同じ PC での名前。無ければ code と同じ |
| `LICTOR_REGISTRY_CERT_FILE`、`LICTOR_REGISTRY_KEY_FILE` | Lictor の証明書と秘密鍵 (PEM) のファイル |
| `LICTOR_REGISTRY_PEER_KEY` | 登録先の公開鍵の SHA-256 (小文字の hex) |
| `LICTOR_REGISTRY_AUTH_FILE` | 要求ごとに添える資格のファイル |

- 秘密の値は環境変数に置かない。子のプロセスは環境変数を受け継ぐためである。
- 途中までしか設定していないときは登録に失敗し、Lictor は単独で動く。黙って Concordia に戻ることはしない。

## 送り分け

| 行き先 | 要求 |
|---|---|
| 登録先 | `/v1/sessions*` (登録、更新、終了、イベント、transcript、許可と質問のカード、pending tasks)、`/v1/stat/*`、配送 |
| Concordia | 上のほか全部 (chat、日報、協働、委託、クラウド投入、タスク作成、実装の道具、local PR、テストの宣言、費用、競合確認) |

- 要求と応答の JSON は、[Concordia クライアント契約](concordia-client.md) の物と同じ。変わるのは運び方だけである。
- 登録先が返したセッションの秘密は、Concordia へ送らない。本人の端末印は、登録先へ送らない。
- 登録先に無い口 (`discord-channels`) は、404 として扱う。

| 登録先の断り | Lictor の中での扱い |
|---|---|
| 資格か秘密が確かめられない | 401 |
| 本文の形、版の違い | 400 |
| 無いセッション、無い問い | 404 |
| 登録済み、閉じた問い | 409 |
| 混んでいる (何もしていない) | 429 |
| 登録先の失敗 | 503。変更の要求は、結果不明として扱う |
| つながらない (送っていない) | 送っていないので、もう一度送ってよい |

## 起動の段

登録先が起動したセッションでは、`POST /v1/sessions/:id/launch-stage` で段の終わりを知らせる。中身は
[セッションの起動の API](session-launch.md#段の知らせ-c-版) にある。Concordia にはこの口が無く、送らない。

## 配送

WebSocket の代わりに、Lictor から「ここまで受け取った。次があれば返してほしい」と聞く。登録先は 10 秒まで待ってから答える。

- 配送には番号が付く。受け取り終えた番号だけを次の要求で告げるので、接続が切れても抜けない。
- つながった直後に `{ type: "hello", registered: true }` を 1 度渡す。ほかの部分は、WebSocket のときと同じ順に動く。
- 失敗したら 1 秒から 30 秒まで空けて聞き直す。セッションが無いか秘密が違うと言われたら、止める。

| 入力・状況 | 期待結果 |
|---|---|
| 設定が無い | 全部が Concordia へ行く。今と同じ |
| 設定がある | 登録とそのセッションの要求だけが登録先へ行く |
| 接続を入れていない実行ファイルに設定した | 登録に失敗し、単独で動く |
| 配送の途中で接続が切れる | つなぎ直した後、同じ番号の次から届く |
| 登録先が止まっている | 登録に失敗し、単独で動く |
| 登録の札が無い | 起動の段を知らせない |
| 自分宛ての `session.stop` が届く | 登録先が起動したセッションなら、記録を残して終える。ほかでは何もしない |
