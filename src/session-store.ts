/**
 * 1 起動分のセッション用フォルダを用意し、 claude に渡せるかを決める.
 *
 * フォルダを作れない起動と claude に渡せない起動は理由を返すだけで、 起動は止めない。
 * 呼び出し側が理由を Concordia へ知らせる。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { isWorkspaceTrusted } from "./claude-session-launch.js";
import type { SkillStrategy } from "./provider.js";
import {
  prepareSessionsRoot,
  resolveSessionRoot,
  type ResolveSessionRootInput,
  type SessionRootUnavailableReason,
} from "./session-dir.js";
import { SkillInjector } from "./skill-injector.js";

export const SESSION_DIR_UNAVAILABLE_KIND = "lictor.session_dir.unavailable";

export type SessionDirProblem =
  | SessionRootUnavailableReason
  | "session-dir-create-failed"
  | "workspace-untrusted";

export interface SessionStore {
  /** セッション用フォルダを持たない起動では null。 */
  injector: SkillInjector | null;
  /** セッション用フォルダを claude の追加フォルダにできるか。 */
  addSessionDir: boolean;
  problem: SessionDirProblem | null;
}

export interface OpenSessionStoreInput extends ResolveSessionRootInput {
  sessionId: string;
  strategy: SkillStrategy;
  /** Override (tests). */
  claudeJsonPath?: string;
}

export function openSessionStore(input: OpenSessionStoreInput): SessionStore {
  const without = (problem: SessionDirProblem): SessionStore =>
    ({ injector: null, addSessionDir: false, problem });
  const root = resolveSessionRoot(input);
  if (!root.ok) return without(root.reason);
  let injector: SkillInjector;
  try {
    prepareSessionsRoot(root.sessionsRoot);
    injector = new SkillInjector(input.sessionId, input.strategy, { sessionsRoot: root.sessionsRoot });
  } catch {
    return without("session-dir-create-failed");
  }
  const trusted = isWorkspaceTrusted(root.workspaceRoot, input.claudeJsonPath);
  return { injector, addSessionDir: trusted, problem: trusted ? null : "workspace-untrusted" };
}
