/**
 * セッション中に内容が変わる skill の一覧.
 *
 * claude は skill の名前と description を起動時にしか読まないので、 起動後に初めて
 * 作る skill は見えず、 description に件数や branch を入れても古いまま残る。 起動前に
 * 空の状態で用意し、 description は固定する。
 *
 * @implements SPEC-SESSION-DIR-LOCATION (spec/feature/session-dir-location.md)
 */

import { renderSkillMd, type SkillInjector } from "./skill-injector.js";

export interface LiveSkill {
  name: string;
  description: string;
  /** 最初の内容が届くまでの本文。 */
  empty: string;
}

export const PENDING_TASKS_SKILL: LiveSkill = {
  name: "lictor-pending-tasks",
  description: "Pending tasks queued for this session (read for the current list)",
  empty: "_No pending tasks have been received yet._",
};

export const CONFLICTS_SKILL: LiveSkill = {
  name: "lictor-conflicts",
  description: "Other sessions active on this repo / branch (read for the current list)",
  empty: "_No conflict information has been received yet._",
};

export const CURRENT_TASK_SKILL: LiveSkill = {
  name: "lictor-current-task",
  description: "Current task and branch claimed by this Lictor-wrapped session",
  empty: "_No task has been declared yet._",
};

export const SESSION_STATE_SKILL: LiveSkill = {
  name: "lictor-session-state",
  description: "Live git snapshot for the current Lictor-wrapped session (auto-refreshed)",
  empty: "_No snapshot has been taken yet._",
};

export const LIVE_SKILLS: readonly LiveSkill[] = [
  PENDING_TASKS_SKILL, CONFLICTS_SKILL, CURRENT_TASK_SKILL, SESSION_STATE_SKILL,
];

/** 起動前に空の状態を書く。 失敗しても起動は続ける。 */
export function seedLiveSkills(injector: Pick<SkillInjector, "writeSkill">): void {
  for (const skill of LIVE_SKILLS) {
    try {
      injector.writeSkill(
        skill.name,
        renderSkillMd({ name: skill.name, description: skill.description, body: skill.empty }),
      );
    } catch {
      // best-effort
    }
  }
}
