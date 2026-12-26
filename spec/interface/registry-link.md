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
