const OWNER_STAMP_HEADER = "x-concordia-owner-stamp";
const OWNER_STAMP_MIN_LENGTH = 32;
// eslint-disable-next-line no-control-regex -- reject control bytes in HTTP header values
const CONTROL_CHAR_RE = /[\x00-\x1f\x7f]/;
const LINE_BREAK_RE = /[\r\n]/;

function hasSpawnId(metadata: Record<string, unknown> | undefined): boolean {
  if (!metadata) return false;
  const raw = metadata.concordia_spawn_id;
  if (raw === undefined || raw === null) return false;
  if (typeof raw === "string") return raw.trim().length > 0;
  return true;
}

function validStamp(ownerStamp: string | null | undefined): string | null {
  if (typeof ownerStamp !== "string" || LINE_BREAK_RE.test(ownerStamp)) return null;
  const trimmed = ownerStamp.trim();
  if (trimmed.length < OWNER_STAMP_MIN_LENGTH || CONTROL_CHAR_RE.test(trimmed)) return null;
  return trimmed;
}

// Fixed diagnostics only: never include stamp values.
export default {
  post: (
    result: Record<string, string>,
    metadata: Record<string, unknown> | undefined,
    ownerStamp: string | null | undefined,
  ): true | string => {
    if (result["content-type"] !== "application/json") {
      return "register headers missing json content-type";
    }
    const stamp = validStamp(ownerStamp);
    const shouldAttach = !hasSpawnId(metadata) && stamp !== null;
    const hasHeader = Object.prototype.hasOwnProperty.call(result, OWNER_STAMP_HEADER);
    if (shouldAttach) {
      if (!hasHeader || result[OWNER_STAMP_HEADER] !== stamp) {
        return "direct terminal register missing valid owner stamp header";
      }
    } else if (hasHeader) {
      return "owner stamp header attached when spawn id present or stamp invalid";
    }
    return true;
  },
};
