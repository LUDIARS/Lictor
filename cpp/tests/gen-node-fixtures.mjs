// Regenerates tests/node-cases.json: node:path (posix) and Number#toString /
// JSON.stringify results the C++ port must reproduce exactly.
//   node cpp/tests/gen-node-fixtures.mjs
import { writeFileSync } from "node:fs";
import { posix } from "node:path";

const paths = ["", ".", "..", "/", "//", "///a//b/", "a/b/../c", "a/../../b", "../../x/./y", "/a/b/../../..",
  "./", "a/", "/a/./b/.", "a/b/c/..", "..a/.b/...", "/..", "a//b//", "./.././", "日本/語/../パス", "a/.../b"];
const pairs = [["/a/b", "/a/b/c"], ["/a/b/c", "/a"], ["/", "/x"], ["/x", "/"], ["/a/bc", "/a/b"], ["/a/b", "/a/b"],
  ["/a/b/", "/a/b"], ["/a", "/b/c"], ["rel", "rel/sub"], ["/a/b", "/a/bx/y"]];
const joins = [["a", "b"], ["", ""], ["/", "a"], ["a", "", "b/"], ["/x", "../y"], ["a", "/b"], [".", "."], ["state", "claude-session-lictor-1.txt"]];
const numbers = [0, -0, 1, -1, 0.1, 1.5e300, 1e21, 1e20, 123456789012345680000, 1e-7, 1.234e-7, 0.000001, 5e-324,
  2 ** 53, 2 ** 53 + 2, -123.456, 100, 1e6, 3.14159, 1 / 3, 12345678901234567890];
const strings = ["plain", "q\"b\\s", "\b\f\n\r\t\u0000\u001f\u007f", "/slash", "日本語  ", "😀"];

const cases = {
  normalize: paths.map((p) => [p, posix.normalize(p)]),
  dirname: paths.map((p) => [p, posix.dirname(p)]),
  resolve: paths.map((p) => [p, posix.resolve("/cwd/sub", p)]),
  relative: pairs.map(([a, b]) => [a, b, posix.relative(a, b)]),
  join: joins.map((parts) => [parts, posix.join(...parts)]),
  number: numbers.map((n) => [n, String(n)]),
  quote: strings.map((s) => [s, JSON.stringify(s)]),
  stringify: [
    [{ b: 1, 2: "x", a: [1, { "10": true, "1": null }], 0: 0 }, 0],
    [{ hookSpecificOutput: { hookEventName: "Stop", additionalContext: "line\nnext" }, arr: [], obj: {} }, 2],
  ].map(([v, indent]) => [v, indent, JSON.stringify(v, null, indent)]),
};
writeFileSync(new URL("./node-cases.json", import.meta.url), JSON.stringify(cases, null, 1) + "\n");
console.log("wrote node-cases.json");
