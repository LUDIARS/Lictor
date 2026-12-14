// Regenerates tests/node-cases.json: node:path (posix and win32) and
// Number#toString / JSON.stringify results the C++ port must reproduce exactly.
//   node cpp/tests/gen-node-fixtures.mjs
import { writeFileSync } from "node:fs";
import { posix, win32 } from "node:path";

const paths = ["", ".", "..", "/", "//", "///a//b/", "a/b/../c", "a/../../b", "../../x/./y", "/a/b/../../..",
  "./", "a/", "/a/./b/.", "a/b/c/..", "..a/.b/...", "/..", "a//b//", "./.././", "日本/語/../パス", "a/.../b"];
const pairs = [["/a/b", "/a/b/c"], ["/a/b/c", "/a"], ["/", "/x"], ["/x", "/"], ["/a/bc", "/a/b"], ["/a/b", "/a/b"],
  ["/a/b/", "/a/b"], ["/a", "/b/c"], ["rel", "rel/sub"], ["/a/b", "/a/bx/y"]];
const joins = [["a", "b"], ["", ""], ["/", "a"], ["a", "", "b/"], ["/x", "../y"], ["a", "/b"], [".", "."], ["state", "claude-session-lictor-1.txt"]];
const numbers = [0, -0, 1, -1, 0.1, 1.5e300, 1e21, 1e20, 123456789012345680000, 1e-7, 1.234e-7, 0.000001, 5e-324,
  2 ** 53, 2 ** 53 + 2, -123.456, 100, 1e6, 3.14159, 1 / 3, 12345678901234567890];
const strings = ["plain", "q\"b\\s", "\b\f\n\r\t\u0000\u001f\u007f", "/slash", "日本語  ", "😀"];

// path.win32 reads process.cwd() and process.env["=X:"] (per-drive cwd).
// Pin both so the fixtures do not depend on where this runs.
const WIN_CWD = "C:\\Users\\Neco\\ws";
const WIN_DRIVE_CWD = { "=D:": "D:\\data\\proj", "=E:": "C:\\not-e" };
function withWinProcess(fn) {
  // POSIX setenv rejects names with '=', so swap in a plain object instead.
  const realCwd = process.cwd;
  const realEnv = process.env;
  process.cwd = () => WIN_CWD;
  process.env = { ...realEnv, ...WIN_DRIVE_CWD };
  try {
    return fn();
  } finally {
    process.cwd = realCwd;
    process.env = realEnv;
  }
}
const winPaths = ["", ".", "..", "\\", "/", "\\\\", "C:", "c:", "C:\\", "C:/", "C:\\..\\..", "C:foo\\..\\bar", "c:\\a\\\\b\\",
  "C:\\Users\\Neco\\Ars\\.claude\\state", "C:/Users/Neco/./Ars/../x/", "D:rel\\x", "E:other", "F:", "Z:\\",
  "\\foo", "\\foo\\..\\..\\bar", "a\\b/c\\..\\d", "..\\..\\x", "a:b", "foo:bar\\x", "c:..\\x", "1:\\x",
  "\\\\server", "\\\\server\\", "\\\\server\\share", "\\\\server\\share\\", "//server/share/a/../b", "\\\\server\\\\share\\a",
  "\\\\\\server\\share", "\\\\.\\PIPE\\x", "\\\\?\\C:\\x\\..\\y", "\\\\?\\COM1:\\x", "\\\\.\\", "\\\\?",
  "CON", "CONx", "con:", "nul:a", "COM\xb9:x", "com1:", "AUX\\a", "LPT3:\\b", "x\\CON:y", "日本\\語\\..\\パス", "C:\\ユーザー\\ネコ\\",
  "a\\😀", "C:\\a:\\b", "./a:b", "a:/b"];
const winPairs = [["C:\\Users\\Neco", "c:\\users\\neco\\ars"], ["C:\\a\\b", "C:\\a\\b\\c"], ["C:\\a\\b\\c", "C:\\a"],
  ["C:\\", "C:\\foo"], ["C:\\foo\\bar", "C:\\"], ["C:\\a", "D:\\a"], ["C:\\a\\bc", "C:\\a\\b"], ["C:\\A\\B", "c:\\a\\b"],
  ["\\\\srv\\share\\a", "\\\\srv\\share\\b\\c"], ["\\\\srv\\share", "\\\\srv\\share\\x"], ["\\\\srv\\share\\x", "\\\\srv\\share"],
  ["\\\\a\\b", "\\\\c\\d"], ["rel\\x", "rel\\y"], ["C:\\Ä\\x", "C:\\ä\\y"], ["C:\\İ\\x", "C:\\i̇\\y"],
  ["C:\\İx\\a\\b", "C:\\İX\\a"], ["C:\\K\\x", "C:\\\u212a\\y"], ["C:\\Ω\\日本", "C:\\ω\\日本\\x"], ["C:\\x\\", "C:\\x\\y\\"],
  ["D:", "D:\\data"], ["E:", "E:\\q"]];
const winJoins = [["a", "b"], ["", ""], ["C:", "x"], ["C:\\", "..", "y"], ["\\\\server", "share"], ["//server", "share", "f"],
  ["\\\\", "x"], ["///", "x"], ["/", "/a"], ["x", "CON:y"], ["a", "C:\\b"], ["state", "claude-session-lictor-1.txt"],
  ["C:\\ws", ".lictor", "attached"], ["\\\\.\\", "pipe"]];
const winResolves = [["x"], ["."], [""], ["C:\\abs"], ["c:"], ["D:"], ["D:sub"], ["E:"], ["E:x"], ["F:y"], ["\\root"],
  ["\\\\srv\\share", "..\\b"], ["\\\\srv\\share\\a", "..\\b"], ["C:\\a", "D:\\b", "x"], ["D:\\b", "c:x"], ["C:\\a", "c:x"],
  ["/abs/posix"], ["C:\\ws", ".lictor", "attached"], ["\\\\.\\pipe\\x", ".."], []];
// toLowerCase (win32.relative folds case) over the blocks holding cased letters.
const lowerBlocks = [[0x20, 0x2fff], [0xa640, 0xa7ff], [0xab70, 0xabbf], [0xff00, 0xff5f], [0x10400, 0x105ff],
  [0x10c80, 0x10cff], [0x118a0, 0x118df], [0x16e40, 0x16e7f], [0x1e900, 0x1e95f]];
const lowerInputs = lowerBlocks.map(([a, b]) => String.fromCodePoint(...Array.from({ length: b - a + 1 }, (_, i) => a + i)));

const cases = {
  normalize: paths.map((p) => [p, posix.normalize(p)]),
  dirname: paths.map((p) => [p, posix.dirname(p)]),
  resolve: paths.map((p) => [p, posix.resolve("/cwd/sub", p)]),
  relative: pairs.map(([a, b]) => [a, b, posix.relative(a, b)]),
  join: joins.map((parts) => [parts, posix.join(...parts)]),
  win32: withWinProcess(() => ({
    cwd: WIN_CWD,
    driveCwd: WIN_DRIVE_CWD,
    isAbsolute: winPaths.map((p) => [p, win32.isAbsolute(p)]),
    normalize: winPaths.map((p) => [p, win32.normalize(p)]),
    dirname: winPaths.map((p) => [p, win32.dirname(p)]),
    resolve: [...winResolves, ...winPaths.map((p) => [p])].map((parts) => [parts, win32.resolve(...parts)]),
    relative: [...winPairs, ...winPaths.slice(0, 20).map((p) => [p, "C:\\Users\\Neco\\x"])].map(([a, b]) => [a, b, win32.relative(a, b)]),
    join: [...winJoins, ...winPaths.map((p) => [p, "z"])].map((parts) => [parts, win32.join(...parts)]),
    lower: lowerInputs.map((s) => [s, s.toLowerCase()]),
  })),
  number: numbers.map((n) => [n, String(n)]),
  quote: strings.map((s) => [s, JSON.stringify(s)]),
  stringify: [
    [{ b: 1, 2: "x", a: [1, { "10": true, "1": null }], 0: 0 }, 0],
    [{ hookSpecificOutput: { hookEventName: "Stop", additionalContext: "line\nnext" }, arr: [], obj: {} }, 2],
  ].map(([v, indent]) => [v, indent, JSON.stringify(v, null, indent)]),
};
writeFileSync(new URL("./node-cases.json", import.meta.url), JSON.stringify(cases, null, 1) + "\n");
console.log("wrote node-cases.json");
