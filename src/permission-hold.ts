/**
 * Claude が許可を聞いている間を数え、 その間に届いた文を止めるための状態。
 *
 * 開いている間は PendingQuestionGate の `"permission"` で文を保留し、 許可が済んでから
 * 到着順に流す。 許可への答えは止めない:
 *
 *  - カードや登録先からの答え ({@link answeredRequest})
 *  - Enter だけの inject (`/enter`・🙄)。 Discord から画面を確定する操作 ({@link answered})
 *  - 端末での打鍵 ({@link noteLocalKeys})。 見るだけで、 書き換えも止めもしない。 数字や Esc は
 *    添え書きの途中でも打つので数えず、 ツールの結果が出るのを待つ
 *
 * 時間では閉じない。 人が居ないまま文を流すと、 それが答えになってしまうため。
 *
 * @implements SPEC-PERMISSION-HOLD (spec/feature/permission-hold.md)
 */

/** 答えてから文を流すまでの間。 画面が閉じて入力欄に戻るのを待つ。 */
export const PERMISSION_SETTLE_MS = 500;

/** 済んだツールを覚えておく数。 通知が結果より遅れて来たとき、 終わった許可で止めないため。 */
const FINISHED_TOOLS = 64;

export interface PermissionHoldGate {
  openQuestion: (id: string, policy: "permission") => void;
  resolveQuestion: (id: string) => void;
}

interface OpenPermission {
  requestId: string;
  /** hook が渡さない版の Claude では null。 そのときは、 どの tool_result でも閉じる。 */
  toolUseId: string | null;
}

export class PermissionHold {
  private open: OpenPermission[] = [];
  private readonly settling = new Set<string>();
  private finished: string[] = [];

  constructor(
    private readonly gate: PermissionHoldGate,
    private readonly after: (ms: number, run: () => void) => void = (ms, run) => {
      setTimeout(run, ms).unref?.();
    },
  ) {}

  /** 許可の画面が開いているか (答えた直後の、 閉じるのを待つ間を含む)。 */
  isOpen(): boolean {
    return this.open.length > 0 || this.settling.size > 0;
  }

  asked(requestId: string, toolUseId: string | null): void {
    if (toolUseId !== null && this.finished.includes(toolUseId)) return;
    this.open.push({ requestId, toolUseId });
    this.gate.openQuestion(gateId(requestId), "permission");
  }

  /** どの要求への答えか分からない打鍵。 画面に出ているのは、 いちばん古い物。 */
  answered(): void {
    if (this.open.length > 0) this.close((_, index) => index === 0);
  }

  answeredRequest(requestId: string): void {
    this.close((item) => item.requestId === requestId);
  }

  noteToolResult(toolUseId: string): void {
    this.finished = [...this.finished, toolUseId].slice(-FINISHED_TOOLS);
    this.close((item) => item.toolUseId === null || item.toolUseId === toolUseId);
  }

  /** Claude が入力待ちに戻った。 許可の画面は残っていない。 */
  noteIdle(): void {
    this.close(() => true);
  }

  noteLocalKeys(keys: string): void {
    if (keys === "\r") this.answered();
  }

  private close(which: (item: OpenPermission, index: number) => boolean): void {
    const closing = this.open.filter(which);
    this.open = this.open.filter((item) => !closing.includes(item));
    for (const { requestId } of closing) {
      this.settling.add(requestId);
      this.after(PERMISSION_SETTLE_MS, () => {
        this.settling.delete(requestId);
        this.gate.resolveQuestion(gateId(requestId));
      });
    }
  }
}

function gateId(requestId: string): string {
  return `permission:${requestId}`;
}
