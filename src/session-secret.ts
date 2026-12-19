import { contract } from './contracts/contract-runtime.js'; /* augur-inject:import:0d962db9 */
import augurContract_1af97a94 from './contracts/owner-stamp-env.contract.js'; /* augur-inject:contract-predicate:f6c9c456 */
import augurContract_6a5a4f34 from './contracts/register-headers.contract.js'; /* augur-inject:contract-predicate:443d4316 */
import augurContract_f9598c9e from './contracts/session-auth-headers.contract.js'; /* augur-inject:contract-predicate:98b029c4 */
/**
 * Session secret and direct-terminal owner stamp handling for Concordia
 * anti-spoofing (Stage 6 / actio:ac7a1717-06f5-43c6-b291-168cd44fb1e1).
 *
 * - `CONCORDIA_OWNER_STAMP` (≥ 32 chars) is extracted once at Lictor startup
 *   and deleted from `env` (case-insensitively) before any wrapped AI child
 *   process is spawned.
 * - `x-concordia-owner-stamp` is attached ONLY to direct terminal session
 *   registrations (no `concordia_spawn_id`).
 * - `session_secret` returned by `POST /v1/sessions` is held strictly in
 *   memory and paired with `x-concordia-session-id` as
 *   `x-concordia-session-secret` on subsequent Concordia requests.
 * - Plaintext secrets/stamps must never appear in logs, error responses,
 *   metadata bodies, or child process environments.
 */

export const SESSION_ID_HEADER = "x-concordia-session-id";
export const SESSION_SECRET_HEADER = "x-concordia-session-secret";
export const OWNER_STAMP_ENV = "CONCORDIA_OWNER_STAMP";
export const OWNER_STAMP_HEADER = "x-concordia-owner-stamp";
export const OWNER_STAMP_MIN_LENGTH = 32;

// eslint-disable-next-line no-control-regex -- reject control characters in HTTP header values
const CONTROL_CHAR_RE = /[\x00-\x1f\x7f]/;
const LINE_BREAK_RE = /[\r\n]/;

/** Normalize an optional owner stamp; values shorter than 32 chars or with control bytes are ignored. */
export function normalizeOwnerStamp(value: unknown): string | null {
  if (typeof value !== "string" || LINE_BREAK_RE.test(value)) return null;
  const trimmed = value.trim();
  if (trimmed.length < OWNER_STAMP_MIN_LENGTH || CONTROL_CHAR_RE.test(trimmed)) return null;
  return trimmed;
}

/** Normalize an optional session secret returned by Concordia; empty/control values become null. */
export function normalizeSessionSecret(value: unknown): string | null {
  if (typeof value !== "string" || LINE_BREAK_RE.test(value)) return null;
  const trimmed = value.trim();
  if (trimmed.length === 0 || CONTROL_CHAR_RE.test(trimmed)) return null;
  return trimmed;
}

/** Normalize an HTTP header session identifier. */
function normalizeSessionId(value: unknown): string | null {
  if (typeof value !== "string" || LINE_BREAK_RE.test(value)) return null;
  const trimmed = value.trim();
  if (trimmed.length === 0 || CONTROL_CHAR_RE.test(trimmed)) return null;
  return trimmed;
}

/** Return true when session registration metadata carries a Concordia spawn identity. */
export function hasConcordiaSpawnId(metadata: Record<string, unknown> | undefined): boolean {
  if (!metadata) return false;
  const raw = metadata.concordia_spawn_id;
  if (raw === undefined || raw === null) return false;
  if (typeof raw === "string") return raw.trim().length > 0;
  return true;
}

/**
 * Extract `CONCORDIA_OWNER_STAMP` from `env` once and delete every
 * case-insensitive copy of the key from `env` so wrapped child processes
 * never inherit it. Returns null when unset, empty, or shorter than 32 chars.
 */
export function takeOwnerStampFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let stamp: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== OWNER_STAMP_ENV) continue;
    const normalized = normalizeOwnerStamp(env[key]);
    if (normalized !== null && stamp === null) {
      stamp = normalized;
    }
    delete env[key];
  }
  return stamp;
}
// @ts-expect-error augur-inject
takeOwnerStampFromEnv = contract(takeOwnerStampFromEnv, { ...augurContract_1af97a94, contractId: 'C-21', mode: 'observe', sample: 1, where: 'src/session-secret.ts:64', rule: 'contract-wrap', id: '1af97a94' }); /* augur-inject:contract-wrap:1af97a94 */

/**
 * Return a shallow copy of `env` with every case-insensitive
 * `CONCORDIA_OWNER_STAMP` key removed, leaving the input untouched.
 */
export function stripOwnerStampEnv(env: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const out: NodeJS.ProcessEnv = { ...env };
  for (const key of Object.keys(out)) {
    if (key.toUpperCase() === OWNER_STAMP_ENV) {
      delete out[key];
    }
  }
  return out;
}

/**
 * Build HTTP headers for `POST /v1/sessions`. Attaches
 * `x-concordia-owner-stamp` only for direct terminal launches (no
 * `concordia_spawn_id` in metadata) with a valid ≥ 32-char owner stamp.
 */
export function buildRegisterHeaders(
  metadata: Record<string, unknown> | undefined,
  ownerStamp: string | null | undefined,
): Record<string, string> {
  const headers: Record<string, string> = { "content-type": "application/json" };
  if (hasConcordiaSpawnId(metadata)) return headers;
  const normalized = normalizeOwnerStamp(ownerStamp);
  if (normalized !== null) {
    headers[OWNER_STAMP_HEADER] = normalized;
  }
  return headers;
}
// @ts-expect-error augur-inject
buildRegisterHeaders = contract(buildRegisterHeaders, { ...augurContract_6a5a4f34, contractId: 'C-22', mode: 'observe', sample: 1, where: 'src/session-secret.ts:96', rule: 'contract-wrap', id: '6a5a4f34' }); /* augur-inject:contract-wrap:6a5a4f34 */

/**
 * Build `x-concordia-session-id` + `x-concordia-session-secret` headers when
 * both values are valid; returns an empty object otherwise (compatible with
 * older Concordia servers that do not issue `session_secret`).
 */
export function buildSessionAuthHeaders(
  sessionId: string | null | undefined,
  sessionSecret: string | null | undefined,
): Record<string, string> {
  const sid = normalizeSessionId(sessionId);
  const secret = normalizeSessionSecret(sessionSecret);
  if (sid === null || secret === null) return {};
  return {
    [SESSION_ID_HEADER]: sid,
    [SESSION_SECRET_HEADER]: secret,
  };
}
// @ts-expect-error augur-inject
buildSessionAuthHeaders = contract(buildSessionAuthHeaders, { ...augurContract_f9598c9e, contractId: 'C-23', mode: 'observe', sample: 1, where: 'src/session-secret.ts:114', rule: 'contract-wrap', id: 'f9598c9e' }); /* augur-inject:contract-wrap:f9598c9e */

/**
 * Replace any plaintext secret values in diagnostic text before logging or
 * throwing so upstream echoes cannot leak credentials.
 */
export function redactSecrets(
  text: string,
  secrets: ReadonlyArray<string | null | undefined>,
): string {
  let out = text;
  for (const secret of secrets) {
    if (!secret) continue;
    if (out.includes(secret)) {
      out = out.split(secret).join("[REDACTED]");
    }
  }
  return out;
}
