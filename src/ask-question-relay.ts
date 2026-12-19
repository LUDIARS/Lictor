/**
 * Relay Claude Code's `AskUserQuestion` tool invocations to Concordia's
 * `POST /v1/sessions/:id/pending-question` API, so the question can be
 * surfaced through Discord (or any other UI Concordia speaks).
 *
 * Why this lives outside transcript-tail's `lineToFrame`:
 *
 *  - `lineToFrame` is a pure converter (line → frame). Keeping it side-
 *    effect-free makes it trivially testable and reusable from non-tail
 *    contexts (e.g. Web UI replay).
 *  - The AskUserQuestion relay needs network access, a sessionId, and a
 *    fire-and-forget posture — it's an action, not a transform.
 *
 * Codex CLI does not expose an `AskUserQuestion` tool, so this module is
 * Claude-Code-shaped. Codex provider's rollout JSONL will simply never
 * trip the detector.
 */
import type { ProviderConfig } from "./provider.js";

const POST_TIMEOUT_MS = 2000;
const EXIT_PLAN_MODE_PLAN_MAX_CHARS = 1500;
const EXIT_PLAN_MODE_FALLBACK_PLAN = "(プラン本文なし)";
const EXIT_PLAN_MODE_QUESTION_PREFIX = "プラン承認: このプランで進めますか?";
const EXIT_PLAN_MODE_OPTIONS: PendingQuestion["options"] = [
  { label: "承認 (auto-accept edits)" },
  { label: "承認 (編集は手動確認)" },
  { label: "却下 (プラン継続)" },
];

export interface PendingQuestion {
  /**
   * The AskUserQuestion `tool_use` id. Carried so the caller can pair this
   * question with its later `tool_result` (see {@link detectAnsweredQuestionIds})
   * and gate pty injects while the picker is open. Empty string if the line
   * somehow lacked an id (defensive — Claude always stamps one).
   */
  id: string;
  question: string;
  options: Array<{ label: string; description?: string }>;
  /** 複数選択可か (Discord 側の UI 切替用)。未指定は単一選択扱い。 */
  multiSelect?: boolean;
}

/**
 * Parse a single JSONL line from Claude Code's session log and return
 * **all** `AskUserQuestion` invocations found, as an array.
 *
 * Expected Claude shape:
 *
 *   {
 *     type: "assistant",
 *     message: {
 *       content: [
 *         {
 *           type: "tool_use",
 *           name: "AskUserQuestion",
 *           input: {
 *             questions: [
 *               {
 *                 question: "...",
 *                 options: [
 *                   { label: "...", description: "..." },
 *                   ...
 *                 ],
 *                 multiSelect: false,
 *                 ...
 *               },
 *               ...
 *             ]
 *           }
 *         }
 *       ]
 *     }
 *   }
 *
 * Returns an empty array when nothing matches. AskUserQuestion で渡された
 * `questions[]` 配列全部を返すので、 caller が一気に Discord に流せる.
 */
export function detectAskUserQuestion(line: string): PendingQuestion[] {
  let msg: any;
  try {
    msg = JSON.parse(line);
  } catch {
    return [];
  }
  if (!msg || typeof msg !== "object") return [];
  if (msg.type !== "assistant") return [];

  const content = msg.message?.content;
  if (!Array.isArray(content)) return [];

  const out: PendingQuestion[] = [];
  for (const part of content) {
    if (!part || typeof part !== "object") continue;
    if (part.type !== "tool_use") continue;
    if (part.name !== "AskUserQuestion") continue;

    const questions = part.input?.questions;
    if (!Array.isArray(questions) || questions.length === 0) continue;

    const id = typeof part.id === "string" ? part.id : "";
    for (const q of questions) {
      if (!q || typeof q.question !== "string" || !q.question.trim()) continue;
      const options = extractOptions(q.options);
      if (options.length === 0) continue;
      out.push({ id, question: q.question, options });
    }
  }
  return out;
}

/**
 * Parse a single Claude Code JSONL line and return `ExitPlanMode` invocations
 * as pending single-choice questions.
 *
 * The option labels are semantic mirrors of Claude Code's local plan-mode
 * picker, and their array indexes are assumed to match that picker's current
 * order. Lictor intentionally does not try to absorb Claude Code version
 * drift here because answer injection uses the local picker index directly.
 */
export function detectExitPlanMode(line: string): PendingQuestion[] {
  let msg: any;
  try {
    msg = JSON.parse(line);
  } catch {
    return [];
  }
  if (!msg || typeof msg !== "object") return [];
  if (msg.type !== "assistant") return [];

  const content = msg.message?.content;
  if (!Array.isArray(content)) return [];

  const out: PendingQuestion[] = [];
  for (const part of content) {
    if (!part || typeof part !== "object") continue;
    if (part.type !== "tool_use") continue;
    if (part.name !== "ExitPlanMode") continue;

    const id = typeof part.id === "string" ? part.id : "";
    const rawPlan = part.input?.plan;
    const plan = typeof rawPlan === "string"
      ? rawPlan.slice(0, EXIT_PLAN_MODE_PLAN_MAX_CHARS)
      : EXIT_PLAN_MODE_FALLBACK_PLAN;
    out.push({
      id,
      question: `${EXIT_PLAN_MODE_QUESTION_PREFIX}\n\n${plan}`,
      options: EXIT_PLAN_MODE_OPTIONS,
    });
  }
  return out;
}

/**
 * Parse one JSONL line and return the `tool_use_id`s of every `tool_result`
 * it contains. Claude records the answer to an AskUserQuestion as a `user`
 * message whose `tool_result.tool_use_id` equals the original picker's
 * `tool_use` id — empirically the very next line after the picker resolves,
 * whether the answer came from a Discord button or the local keyboard.
 *
 * The caller ({@link PendingQuestionGate}) only acts on ids it has open, so
 * returning *all* tool_result ids (not just question ones) is safe: ordinary
 * tool results are no-ops. Returns an empty array for non-`user` lines.
 */
export function detectAnsweredQuestionIds(line: string): string[] {
  let msg: any;
  try {
    msg = JSON.parse(line);
  } catch {
    return [];
  }
  if (!msg || typeof msg !== "object") return [];
  if (msg.type !== "user") return [];

  const content = msg.message?.content;
  if (!Array.isArray(content)) return [];

  const out: string[] = [];
  for (const part of content) {
    if (!part || typeof part !== "object") continue;
    if (part.type !== "tool_result") continue;
    const id = part.tool_use_id;
    if (typeof id === "string" && id) out.push(id);
  }
  return out;
}

/**
 * `tool_input.questions[]` (AskUserQuestion の入力そのもの) を `PendingQuestion[]`
 * に変換する。 transcript JSONL ではなく **PreToolUse hook が picker-open 時に渡す
 * tool_input** から直接抽出する経路 (= 回答前に Discord へ出すための早期投稿)。
 *
 * id は空文字 (PreToolUse は tool_use id を持たないことがあるため)。 resolve 用の
 * tool_use id↔question_id 対応は従来どおり transcript-tail が後追いで張る
 * (Concordia 側が同一 question を冪等化して同じ question_id に収束させる前提)。
 */
export function extractPendingQuestions(questions: unknown): PendingQuestion[] {
  if (!Array.isArray(questions)) return [];
  const out: PendingQuestion[] = [];
  for (const q of questions) {
    if (!q || typeof q !== "object") continue;
    const question = (q as { question?: unknown }).question;
    if (typeof question !== "string" || !question.trim()) continue;
    const options = extractOptions((q as { options?: unknown }).options);
    if (options.length === 0) continue;
    out.push({ id: "", question, options });
  }
  return out;
}

/**
 * Normalize `questions[i].options` into labeled options.
 *
 * Each option can be `{ label, description }` (the schema Claude documents)
 * or a bare string (some users pass a flat list). Empty / non-string labels
 * are dropped. Order is preserved so the answer-index → label mapping on
 * Concordia's side stays aligned.
 */
export function extractOptions(raw: unknown): Array<{ label: string; description?: string }> {
  if (!Array.isArray(raw)) return [];
  const out: Array<{ label: string; description?: string }> = [];
  for (const opt of raw) {
    if (typeof opt === "string") {
      const s = opt.trim();
      if (s) out.push({ label: s });
      continue;
    }
    if (opt && typeof opt === "object") {
      const label = (opt as { label?: unknown }).label;
      const description = (opt as { description?: unknown }).description;
      if (typeof label === "string" && label.trim()) {
        const normalized = label.trim();
        if (typeof description === "string" && description.trim()) {
          out.push({ label: normalized, description: description.trim() });
        } else {
          out.push({ label: normalized });
        }
      }
    }
  }
  return out;
}

/**
 * Best-effort POST to Concordia. Returns the Concordia-side `question_id` so the
 * caller can pair the picker's `tool_use` id with it (for a later local-resolve
 * notification). Returns null on any failure — a Concordia outage must not slow
 * down or crash the wrapped CLI.
 */
export async function postPendingQuestion(
  baseUrl: string,
  sessionId: string,
  pq: PendingQuestion,
  extraHeaders?: Record<string, string>,
): Promise<number | null> {
  const url = `${baseUrl}/v1/sessions/${encodeURIComponent(sessionId)}/pending-question`;
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), POST_TIMEOUT_MS);
  try {
    const res = await fetch(url, {
      method: "POST",
      headers: { "content-type": "application/json", ...extraHeaders },
      body: JSON.stringify({ question: pq.question, options: pq.options, multi_select: pq.multiSelect === true }),
      signal: ctrl.signal,
    });
    if (!res.ok) return null;
    const json = (await res.json().catch(() => null)) as { question_id?: unknown } | null;
    return typeof json?.question_id === "number" ? json.question_id : null;
  } catch {
    return null; // best-effort
  } finally {
    clearTimeout(timer);
  }
}

/** Answer payload accepted by `POST /v1/sessions/:id/answer-question`. */
export type AnswerQuestionBody =
  | { question_id: number; answer_index: number }
  | { question_id: number; answer_indices: number[] }
  | { question_id: number; other_text: string };

/**
 * Record a locally-typed answer against a Concordia pending-question, so the
 * card shows *what* was answered instead of a content-less "resolved" state.
 *
 * Returns false when Concordia refused (including 409 already-answered, which
 * is the normal race with a button press) or was unreachable — the caller then
 * falls back to a plain resolve so stale buttons still expire. Best-effort:
 * a Concordia outage must never slow down the wrapped CLI.
 */
export async function postAnswerQuestion(
  baseUrl: string,
  sessionId: string,
  body: AnswerQuestionBody,
  extraHeaders?: Record<string, string>,
): Promise<boolean> {
  const url = `${baseUrl}/v1/sessions/${encodeURIComponent(sessionId)}/answer-question`;
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), POST_TIMEOUT_MS);
  try {
    const res = await fetch(url, {
      method: "POST",
      headers: { "content-type": "application/json", ...extraHeaders },
      body: JSON.stringify(body),
      signal: ctrl.signal,
    });
    return res.ok;
  } catch {
    return false; // best-effort
  } finally {
    clearTimeout(timer);
  }
}

/**
 * Notify Concordia that an AskUserQuestion picker resolved locally (answered at
 * the keyboard, no remote answer), so its pending-question is marked answered
 * and any stale Discord/Slack answer buttons stop being actionable. Best-effort.
 */
export async function postResolveQuestion(
  baseUrl: string,
  sessionId: string,
  questionId: number,
  extraHeaders?: Record<string, string>,
): Promise<void> {
  const url = `${baseUrl}/v1/sessions/${encodeURIComponent(sessionId)}/pending-question/${questionId}/resolve`;
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), POST_TIMEOUT_MS);
  try {
    await fetch(url, {
      method: "POST",
      headers: { "content-type": "application/json", ...extraHeaders },
      signal: ctrl.signal,
    });
  } catch {
    // best-effort
  } finally {
    clearTimeout(timer);
  }
}

/**
 * Should this provider's transcript be scanned for AskUserQuestion?
 * Codex CLI doesn't have this tool, so its rollout files are never going
 * to contain one — but checking by name keeps the call site uncluttered.
 */
export function providerSupportsAskUserQuestion(provider: ProviderConfig): boolean {
  return provider.name === "claude";
}
