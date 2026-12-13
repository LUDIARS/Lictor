// Regenerates tests/sanitizer-cases.json from the TypeScript sanitizers, so the
// C++ port is checked against the behaviour that ships today, not a reading of it.
//   npx tsx cpp/tests/gen-sanitizer-fixtures.ts
import { writeFileSync } from "node:fs";
import { sanitizeTitle } from "../../src/osc.js";
import { sanitizeKeySeq, sanitizeRenameArg, sanitizeSlashCmd } from "../../src/sidecar.js";

const utf8 = (s: string) => Buffer.from(s, "utf8");
const inputs: Buffer[] = [
  utf8(""), utf8("plain title"), utf8("\x1b]0;evil\x07tail"), utf8("a\x00b\x7fc\x1fd"),
  utf8("/rename /clear"), utf8("///  spaced  "), utf8("　全角スペース　"), utf8("﻿bom"),
  utf8("x".repeat(250)), utf8("あ".repeat(250)), utf8("a" + "😀".repeat(120)), utf8("😀".repeat(101)),
  utf8("x".repeat(199) + "😀tail"), utf8("\t\r\n keys \x03\x1b[A\x08"), utf8("Clear"), utf8("/compact"),
  utf8("  /Help "), utf8("bad cmd"), utf8("Kelvin"), utf8("İnit"), utf8("a".repeat(41)),
  utf8("a".repeat(42)), utf8("9lives"), utf8(" line sep"), utf8(" nbsp "),
  Buffer.from([0x61, 0xff, 0x62]), Buffer.from([0xe3, 0x81]), Buffer.from([0xed, 0xa0, 0x80, 0x41]),
  Buffer.from([0xf0, 0x9f, 0x98]), Buffer.from([0xc0, 0xaf, 0x2f]), Buffer.from([0xf4, 0x90, 0x80, 0x80]),
];

const b64 = (s: string) => Buffer.from(s, "utf8").toString("base64");
const cases = inputs.map((bytes) => {
  const text = bytes.toString("utf8");
  const slash = sanitizeSlashCmd(text);
  return {
    input: bytes.toString("base64"),
    title: b64(sanitizeTitle(text)),
    rename: b64(sanitizeRenameArg(text)),
    keys: b64(sanitizeKeySeq(text)),
    slash: slash === null ? null : b64(slash),
  };
});
writeFileSync(new URL("./sanitizer-cases.json", import.meta.url), JSON.stringify(cases, null, 1) + "\n");
console.log(`wrote ${cases.length} cases`);
