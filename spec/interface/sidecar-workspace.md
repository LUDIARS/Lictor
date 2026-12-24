---
title: スキルと作業フォルダの読み取りの API
type: interface
service: lictor
domain: session-coordination
status: draft
---

# スキルと作業フォルダの読み取りの API

待ち受け、認証、大きさの上限、共通の error は [sidecar の共通の契約](sidecar-http-api.md) に従う。
どの API も版は 1 で、項目の追加は互換とする。

## skill.list

| 項目 | 内容 |
|---|---|
| 目的 | このセッションに入れたスキルを見る |
| 口 | `GET /v1/skill` |
| 副作用 | なし |
| `waitMs` | 1000 |

応答は `session_dir`、`skills_dir`、`skills` (名前の配列)。スキルの置き場が用意できていなければ 503。

| 入力・状況 | 期待結果 |
|---|---|
| 起動した直後 | 200。Lictor が入れた標準のスキルが並ぶ |

## skill.write

| 項目 | 内容 |
|---|---|
| 目的 | セッションの間だけ効くスキルを足すか、書き換える |
| 口 | `POST /v1/skill` |
| 副作用 | セッションのフォルダの `SKILL.md` |
| `waitMs` | 1000 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | `^[a-z][a-z0-9-]{0,63}$` |
| `content` | 文字列 | 必須 | 32 KiB まで |

応答は `{"ok":true}`。値域に合わなければ 400。同じ名前は置き換える。

| 入力・状況 | 期待結果 |
|---|---|
| 新しい名前 | 200。CLI が読み直して使える |
| `../x` のような名前 | 400。ファイルはできない |
| 32 KiB を超える `content` | 400。前の中身が残る |

## skill.delete

| 項目 | 内容 |
|---|---|
| 目的 | 入れたスキルを外す |
| 口 | `DELETE /v1/skill/<name>` |
| 副作用 | セッションのフォルダのスキルが消える |
| `waitMs` | 1000 |

応答は 200 `{"ok":true}`、無ければ 404 `{"ok":false}`。

| 入力・状況 | 期待結果 |
|---|---|
| 二度目の削除 | 404 `{"ok":false}` |

## workspace.file.read

| 項目 | 内容 |
|---|---|
| 目的 | 離れた所の AI が、セッションの作業フォルダのファイルを読む |
| 口 | `GET /v1/fs/read?path=` |
| 副作用 | なし |
| `waitMs` | 1000 |
| 範囲 | セッションの作業フォルダの下だけ。リンクをたどった先が外なら断る |

`path` (必須) は作業フォルダからの相対。絶対パスは断る。応答は `path`、`content`、`truncated`。
256 KiB で切り、切ったら `truncated:true`。外のパスや無いファイルは 400。

| 入力・状況 | 期待結果 |
|---|---|
| 1 MiB のファイル | 先頭の 256 KiB と `truncated:true` |
| `../` で外へ出るパス | 400。中身は返らない |

## workspace.file.list

| 項目 | 内容 |
|---|---|
| 目的 | フォルダの中を一覧する |
| 口 | `GET /v1/fs/list?path=` (既定 `.`) |
| 副作用 | なし |
| `waitMs` | 1000 |
| 範囲 | `workspace.file.read` と同じ |

応答は `path`、`entries` (名前と種類)、`truncated`。1000 件で切る。error は `workspace.file.read` と同じ。

| 入力・状況 | 期待結果 |
|---|---|
| 1500 件のフォルダ | 1000 件と `truncated:true` |

## workspace.file.search

| 項目 | 内容 |
|---|---|
| 目的 | 作業フォルダの中を正規表現で探す |
| 口 | `GET /v1/fs/grep?pattern=&path=&flags=` |
| 副作用 | なし |
| `waitMs` | 5000。ファイルを 5000 まで読む |
| 範囲 | `workspace.file.read` と同じ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `pattern` | 文字列 | 必須 | 1〜1000 文字。正規表現 |
| `path` | 文字列 | 任意 | 始めるフォルダ |
| `flags` | 文字列 | 任意 | `i`、`m`、`s`、`u` の組 |

応答は `hits` (`file`、`line`、`text`。文は 400 文字まで)、`files_scanned`、`truncated`。100 件、5000 ファイル、4 秒で打ち切る。
1 MB を超えるファイルは飛ばす。1 行は先頭の 4000 バイトだけを調べ、それより長い行があれば `truncated:true` にする。
`pattern` か `flags` が合わなければ 400。

| 入力・状況 | 期待結果 |
|---|---|
| 100 件を超えて当たる | 100 件と `truncated:true` |
| 閉じていない括弧 | 400 |
| 4 秒で終わらない `pattern` | そこまでの `hits` と `truncated:true` |
