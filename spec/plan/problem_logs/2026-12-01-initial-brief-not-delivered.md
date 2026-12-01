# 最初の依頼文が打鍵で届かず担当が待機し続ける

- Status: mitigated (Concordia 側が依頼文ファイルを渡すまで効かない)
- Detected: 2026-12-01
- Actio task: `actio:8a3203bb-9f8b-497e-8f2c-d6de381b3e31` (不具合: `91cd06f8-8293-48af-b074-dc860afe45e7`)

## Symptom

Cc が立てたセッション (repo-brief のリポ担当) への最初の依頼文が届かず、担当は transcript 0 件の
まま約 1 時間待機した。依頼を伝え直す再送も同じ理由で必要になった。

## Cause

最初の依頼文は PTY への打鍵 (`submitInject` / `startupInjectGate`) だけで届けていた。打鍵は
受け取られたかを知れず、TUI が入力を受け付けていないと本文ごと消える。
[2026-11-30 の保留ゲート](2026-11-30-inject-not-submitted.md)を入れた後も起きた。この件で
打鍵がどの時点で落ちたかは、この時点では特定できなかった。

追記 (2026-12-01): 打鍵より前に失う原因の 1 つを特定した
([登録直後の inject が捨てられる](2026-12-01-startup-ws-inject-drop.md))。

## Resolution

env `LICTOR_INITIAL_PROMPT_FILE` で依頼文を受け取り、claude には起動引数で渡す
([仕様](../../feature/initial-prompt-launch-arg.md))。同じ本文の inject は打鍵しない。
渡せないときは `lictor.initial_prompt.fallback` を記録して従来経路に戻る。

## Open questions

- 実 claude が引数の依頼で最初のターンを始めることは未確認 (起動テストは範囲外)。
- claude 以外の provider は打鍵経路のまま。

## Regression guard

`tests/initial-prompt.test.ts`、`tests/initial-prompt-echo.test.ts`。
