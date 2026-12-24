import { contract } from './contracts/contract-runtime.js'; /* augur-inject:import:a82d58a6 */
import augurContract_a7c73687 from './contracts/report-append.contract.js'; /* augur-inject:contract-predicate:aa6aa16c */
/** Safe, route-specific diagnostic; never retain the upstream body or identity. */
export class ReportNotFoundError extends Error {
  constructor() {
    super("report_not_found");
    this.name = "ReportNotFoundError";
  }
}

export function isMissingReportResponse(status: number, text: string): boolean {
  if (status !== 404) return false;
  let body: unknown;
  try {
    body = JSON.parse(text);
  } catch {
    // Non-JSON responses are handled by the existing generic error path.
    return false;
  }
  return typeof body === "object" && body !== null &&
    "error" in body && body.error === "report_not_found";
}
// @ts-expect-error augur-inject
isMissingReportResponse = contract(isMissingReportResponse, { ...augurContract_a7c73687, contractId: 'C-1', mode: 'observe', sample: 1, where: 'src/report-append-error.ts:9', rule: 'contract-wrap', id: 'a7c73687' }); /* augur-inject:contract-wrap:a7c73687 */
