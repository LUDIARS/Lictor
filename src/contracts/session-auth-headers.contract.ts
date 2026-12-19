const SESSION_ID_HEADER = "x-concordia-session-id";
const SESSION_SECRET_HEADER = "x-concordia-session-secret";
// eslint-disable-next-line no-control-regex -- reject control bytes in HTTP header values
const CONTROL_CHAR_RE = /[\x00-\x1f\x7f]/;
const LINE_BREAK_RE = /[\r\n]/;

function validHeaderValue(value: string | null | undefined): string | null {
  if (typeof value !== "string" || LINE_BREAK_RE.test(value)) return null;
  const trimmed = value.trim();
  if (trimmed.length === 0 || CONTROL_CHAR_RE.test(trimmed)) return null;
  return trimmed;
}

// Fixed diagnostics only: never include session secret values.
export default {
  post: (
    result: Record<string, string>,
    sessionId: string | null | undefined,
    sessionSecret: string | null | undefined,
  ): true | string => {
    const sid = validHeaderValue(sessionId);
    const secret = validHeaderValue(sessionSecret);
    const keys = Object.keys(result);
    if (sid !== null && secret !== null) {
      if (keys.length !== 2) return "session auth headers must contain only id and secret";
      if (result[SESSION_ID_HEADER] !== sid || result[SESSION_SECRET_HEADER] !== secret) {
        return "session auth headers did not match session id and secret";
      }
      return true;
    }
    return keys.length === 0 ? true : "session auth headers emitted without complete credentials";
  },
};
