---
task: initial-prompt-launch-arg
project: Lictor
kind: 実装
created: 2026-12-01
memory_links: []
---

# 最初の依頼文を打鍵せず起動引数で渡す

Actio task: `actio:8a3203bb-9f8b-497e-8f2c-d6de381b3e31`

## 目的

Cc が立てるセッション (repo-brief のリポ担当など) への最初の依頼文が PTY への打鍵で届かず、
担当が transcript 0 件のまま待機する (Actio 不具合 91cd06f8-8293-48af-b074-dc860afe45e7)。
最初の依頼文は打鍵せず、起動引数で渡せるようにする。仕様は
`spec/feature/initial-prompt-launch-arg.md` (SPEC-INITIAL-PROMPT-ARG)。

## 変更内容

- env `LICTOR_INITIAL_PROMPT_FILE` で依頼文ファイルを受け取る。
- 検査に通れば Lictor セッションディレクトリへ複製し、claude の起動引数末尾に
  「次のファイルを読み、その依頼に従ってください: <複製の path>」を付ける。本文は引数に載せない。
- 引数で渡したとき、同じ本文の inject / 委託 prompt は重ねて打鍵しない。
- 非対応 provider と検査違反は従来の起動と打鍵経路。違反は警告し Cc へ best-effort で知らせる。

## 完了条件

- [x] 引数組み立て・path 検査・非対応 provider のフォールバック・二重投入しないことの node:test。
- [x] README と DESIGN.md の更新。
- [ ] Revisor local PR の審査通過。

## 検証

- `node --test --import tsx tests/*.test.ts`: 718 件中 717 件通過、1 件 skip。
- `tsc --noEmit`: エラー無し。
- node を代役にして、日本語の位置引数が node-pty と `cmd.exe /d /s /c` を通って崩れないことを確認
  (空白と `&` を含む path を含む)。
- 未実施: 実 claude が `--` の後の依頼を受け取ること (起動テストは範囲外)。

## 範囲外

- 実 claude を起動する起動テスト・セッション動作テスト。
- Concordia 側の依頼文ファイル書き出し (別担当)。
- マージ後の `npm run build` (親の指示を待つ)。
