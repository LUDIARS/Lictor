type Env = Record<string, string | undefined>;

const OWNER_STAMP_ENV = "CONCORDIA_OWNER_STAMP";
const OWNER_STAMP_MIN_LENGTH = 32;
// eslint-disable-next-line no-control-regex -- reject control bytes in HTTP header values
const CONTROL_CHAR_RE = /[\x00-\x1f\x7f]/;

// Fixed diagnostics only: never include env values or secrets.
export default {
  post: (result: string | null, env: Env = process.env): true | string => {
    for (const key of Object.keys(env)) {
      if (key.toUpperCase() === OWNER_STAMP_ENV) {
        return "owner stamp key remained in env";
      }
    }
    if (result === null) return true;
    if (typeof result !== "string" || result !== result.trim()) {
      return "owner stamp result was not trimmed";
    }
    if (result.length < OWNER_STAMP_MIN_LENGTH || CONTROL_CHAR_RE.test(result)) {
      return "invalid owner stamp was accepted";
    }
    return true;
  },
};
