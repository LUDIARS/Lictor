---
title: 登録先への常駐 (lictor-link) の API
type: interface
service: lictor
domain: registry-link
status: implemented
---

# 登録先への常駐 (lictor-link) の API

**Requirement ID: `SPEC-REGISTRY-LINK`**

`lictor-link` は、PC に 1 つ動かす小さな常駐で、[セッションの登録先](session-registry-client.md) への要求を Lictor に代わって送る。
Lictor のサービスとしての鍵と資格は、この常駐だけが持つ。**既定では使わない。** ビルドもしない (`LICTOR_BUILD_REGISTRY_LINK`)。

- Lictor と、その中で動く CLI は、OS から見て同じ利用者である。Lictor が読めるファイルは、CLI からも読める。そのため、秘密の値は
  **別の利用者**で動く常駐に置き、Lictor へは渡さない。
- 認証局 (Cernere) とのセッションは 1 つのサービスに 1 つである。いくつも動く Lictor の代わりに、常駐が 1 つだけ開いて続ける
  (LUDIARS/Cernere の `spec/interface/service-link.md`)。

実装: [`../../cpp/src/link/`](../../cpp/src/link/) と [`../../cpp/src/registry/registry_link.cpp`](../../cpp/src/registry/registry_link.cpp)

## 常駐の設定

`lictor-link --config <設定ファイル>` で始める。設定は JSON で、秘密の値は書かず、それを入れたファイルの場所を書く。知らない項目があれば始めない。

| 項目 | 必須 | 中身 |
|---|---|---|
| `client` | 必須 | Lictor を動かす利用者。名前か、uid (Windows は SID)。常駐と同じ利用者なら始めない |
| `pipe` | 任意 | 口の名前。POSIX は socket の絶対パス (既定 `/run/lictor-link/link.sock`)、Windows は名前付きパイプの名前 (既定 `lictor-link`) |
| `registry` | 必須 | 登録先。`service` (サービスの code) と `url` (`wss://…`) |
| `authority` | 必須 | 認証局。`url`、`keys` (公開鍵の SHA-256。入れ替えの間は 2 つ)、`service` (既定 `cernere`) |
| `clientId` | 必須 | Lictor の登録の client id |
| `clientSecretFile` | 必須 | client secret だけを入れたファイル |
| `keyFile` | 必須 | Ed25519 の秘密鍵 (PEM) のファイル |

- 登録先の鍵は設定に書かない。認証局が渡す一覧で確かめる。
- 登録先と認証局へは、同じ PC でも wss でつなぐ。同じ PC の速い経路 (共有メモリ) は、同じ利用者どうしでしか使えない。

| ファイル | 許可 |
|---|---|
| 鍵、client secret | 常駐の利用者だけが読める。ほかの利用者が読めるか書けるなら、始めない |
| 設定 | ほかの利用者が書けるなら、始めない |
| `lictor-link` の実行ファイル、socket のフォルダ | ほかの利用者が書けない場所に置く。socket のフォルダは、始めるときに確かめる |

常駐のプロセスは、始まるとすぐに、ほかの利用者がメモリを読むことと止めることを断る。できなければ始めない。
Windows では、サービスかタスク スケジューラで、Lictor とは別のログオンとして始める。

PC の管理者 (root、Administrators) は、どのファイルも読める。Lictor を管理者で動かさない。

始まると、標準出力に自分の鍵の指紋を出す。認証局に登録した指紋と見比べる。要求、応答、鍵、資格は記録に出さない。

| 終了コード | 意味 |
|---|---|
| 0 | 止める合図で終わった |
| 1 | 始められない。理由を標準エラーに出す (設定の項目の名前だけで、値は出さない) |
| 2 | 引数が違う |

## Lictor の設定

| 変数 | 中身 |
|---|---|
| `LICTOR_REGISTRY_SERVICE` | 登録先のサービスの code。これがあると、登録先を分ける |
| `LICTOR_REGISTRY_LINK_ACCOUNT` | 常駐の利用者。名前か、uid (Windows は SID)。必須。Lictor と同じ利用者なら使わない |
| `LICTOR_REGISTRY_LINK` | 口の名前。無ければ上の既定 |

## 口

1 つの接続で 1 つの要求を運ぶ。

| 順 | 送る側 | 中身 |
|---|---|---|
| 1 | Lictor | 版の 1 バイト (`1`)。先に、口の持ち主が `LICTOR_REGISTRY_LINK_ACCOUNT` かを確かめる。違えば、何も送らず閉じる |
| 2 | 常駐 | `1` (受ける) か `2` (混んでいる)。`client` でない利用者には、何も答えず閉じる |
| 3 | Lictor | 要求のフレーム |
| 4 | 常駐 | 応答のフレーム |

相手の利用者は、OS に聞く (POSIX は接続の相手の uid、Windows は相手の token とパイプの持ち主)。相手の言うことでは決めない。
Windows のパイプは、`client` のほかの利用者と、ネットワーク越しの接続を、OS の許可でも断る。

フレームは、JSON の長さ、本文の長さ (どちらも 32 bit、little endian)、JSON、本文の順に並べる。JSON は 16 KiB、要求の本文は 1 MiB、
応答の本文は 8 MiB まで。超えるものと、形の違うものは、読まずに閉じる。

| 要求の JSON | 中身 |
|---|---|
| `registry` | 登録先の code。常駐の設定と違えば送らない |
| `method`、`path` | [送り分け](session-registry-client.md#送り分け)で登録先へ行く要求。表に無いものは 404 |
| `session`、`secret` | セッションの番号と、登録で受け取った秘密。確かめるのは登録先 |
| `timeoutMs` | 答えを待つ上限。資格を取る時間も含む |

| 応答の JSON | 中身 |
|---|---|
| `status` | 登録先の答え。`0` は、答えが無い |
| `maybeSent` | `status` が 0 のとき。`false` なら登録先に届いていないので、もう一度送ってよい |
| `reason` | `status` が 0 のとき。表示用 |

同時に受ける要求は 128 まで。つながってから 5 秒の内に要求が揃わなければ閉じる。

## 資格

- 常駐は、始まるとすぐに認証局とのセッションを開き、切れたら開き直す。登録先を呼ぶ資格は、期限の 1 分前まで使い回す。
- 登録先が資格を断ったら、取り直して 1 度だけ送り直す。取り直すのは 30 秒に 1 度まで。断られた要求は何もしていないので、二重にはならない。
- 認証局が止まっている間も、期限の内の資格で続ける。

## 止まったとき

| 入力・状況 | 期待結果 |
|---|---|
| 常駐が動いていない | すぐに「送っていない」になる。登録に失敗し、Lictor は単独で動く |
| セッションの途中で常駐が落ちる | Lictor は動き続ける。配送は 1 秒から 30 秒まで空けて聞き直し、常駐が戻れば続きから届く |
| 要求を渡した後に常駐が落ちる | 結果不明として扱う |
| 常駐をもう 1 つ始める | 口の名前を取れずに終わる。認証局とのセッションを開く前なので、先の常駐は影響を受けない |
| 落ちた常駐の socket が残っている | 新しい常駐が作り直す |
| 別のプログラムが先に口の名前を取っている | 持ち主の利用者が違うので、Lictor は何も送らない |
| `client` でない利用者がつなぐ | 答えずに閉じる |

## 確かめ方

`cpp/tests/link-accounts.sh` (Windows は `.ps1`) が、本物の `lictor-link` を専用の利用者で動かし、ほかの利用者のプログラムから、
ファイル、プロセスのメモリ、口を試す。鍵、資格、認証局、登録先は、試験の中だけの使い捨てである。

## Linux CI で照合する SFPC v4 の範囲

`linux-clang` の通常の CTest で `sfpc4.request.*` と `sfpc4.response.*` を別々に実行する。
`sfpc4.both.*` は二方向にまたがる検査。名前の末尾は 16 進数の operation、または試験名。
`cpp/tests/registry_report.py` は JUnit の各名前と実行済み印を照合し、確認できた結果だけを表と JSON に出す。
既存の 2 スイートも必須。欠落・重複・未実行・失敗・未知の v4 項目があれば不合格とする。

### 要求と成功応答

照合元は Portus の ServiceLinkOperation と Lictor の registry_link.cpp。
ALPN は `ludiars-service/4`、WebSocket は `ludiars-service.4`、契約版は 1。
0901–090f は実装上の暫定番号。登録先との正式採番や互換性は相手側でも確認する。
いずれも通常の要求。接続内の requestId で応答を対応付ける。chain や call を追加しない。
サービス資格を使い、登録先に対する subject_auth は空。CBOR の params と応答の項目を下表に示す。
括弧の中は省略可。B は文字列 body（元の本文なしなら `{}`）、S は文字列 session と secret、
R は文字列 reply。S はセッション用の 2 ヘッダーから取り出し、欠落時は空文字になる。認可判定は登録先が行う。

|operation|呼出し|params|応答|
|---|---|---|---|
|0501|open_session|key|session, token, expiresInMs, register|
|0502|issue_service_auth|session, audience|token, expiresInMs|
|0503|wait_register|session, revision|(register)|
|0901|登録 POST /v1/sessions|B|R|
|0902|終了 DELETE|S, B|R|
|0903|状態 PATCH|S, B|R|
|0904|PATCH working-targets|S, B|R|
|0905|POST event|S, B|R|
|0906|POST /v1/stat/{id}|S, B|R|
|0907|POST transcript-frame|S, B|R|
|0908|POST permission-request|S, B|R|
|0909|POST pending-question|S, B|R|
|090a|POST answer-question|S, B|R|
|090b|POST pending-question/{n}/resolve|S, question（整数 n）|R|
|090c|GET pending-tasks|S, B|R|
|090d|POST session-end-done|S, B|R|
|090e|POST deliveries|S, after, waitMs|messages 配列、配送側で seq も必要|
|090f|POST launch-stage|S, B|R|

相対名の基点は `/v1/sessions/{id}`。090e の after と wait_ms は数値でなければ 0 で整数に変換する。
R の内部と B の意味は[登録クライアント](session-registry-client.md)側の責務。
登録では id, provider, repo_path, repo_origin（null 可）, host と任意の branch, transcript_path, metadata を使う。
状態変更は current_task, branch, repo_path, repo_origin, transcript_path, active_repos, metadata の部分更新。
event は kind と任意の payload, ts。履歴は seq, kind, payload に対する persisted を確認する。
転送試験の合成本文は、登録先での業務上の受理を保証しない。

エラーは operation と別の番号空間で、0901–0907 の順に 400, 401, 400, 404, 409, 429, 503 に変換する。
401 では資格の再取得と 1 回の再試行を確認する。応答の型違いや送信後の切断は結果不明。
切断試験では登録先を同一ポートで再起動し、別の要求の成功と先の要求が重複しないことを数える。
並列試験では資格取得後に異なる要求へ逆順で回答し、本文の対応を確かめる。
フレーム単体では requestId 413 の一致も検査する。これは試験値であり予約番号ではない。

### Sidecar の別契約

work_chains.cpp のローカル操作は 1 binding-write、2 service-operate、3 review-submit、
4 pr-submit、5 worktree-operate、6 session-shutdown。上表のサービス操作には含めない。
チェーン利用時の ctx は chain, call（起点は文字列 1）, unitLimit が必須で waitMs, deadline は任意。
Portus の照会は chain, call, afterSeq、取消要求は chain, call, cancelId, reason。
取消応答は disposition, chainState, seq。通常の応答は chain, call, seq, chainState, trace と成功時必須の data。
trace の単位は unit, name, status, seq と条件付きの effect, error、任意の key, after, startedAt,
finishedAt, result, req, res。req があれば to, operation, input、res があれば observed と任意の code。
既存の test_work_chains.cpp が再試行・競合などを扱う。v4 の件数には含めない。

### 委託入力の境界

test_session_registry.cpp の delegated_turns は agy と codex の登録、配送、宛先照合、
初回と追加の入力、合成応答の順序、状態更新を検査する。端末とモデルは代役で、通信試験とは別に数える。
実機では対象の登録済みセッションへの session.inject と履歴・状態の両方を突き合わせる。
端末への書込みや配送確認だけではモデルの応答を示さない。
