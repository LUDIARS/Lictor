// Domain: session-coordination
import type { IncomingHttpHeaders } from "node:http";

/** sidecar が名乗ってよい名前。 待ち受けは 127.0.0.1 だけなので、 これで足りる。 */
const LOCAL_HOSTS: ReadonlySet<string> = new Set(["127.0.0.1", "localhost"]);

/**
 * 要求の送り手がこの PC のプログラムかを、 ヘッダーで確かめる。 断る理由か、 通すなら null。
 *
 * - `Origin` は browser だけが付ける。 sidecar を呼ぶ page は無いので、 値を見ずに断る。
 * - `Host` は loopback の名前だけを通す。
 *
 * CLI・hook・Concordia (Node の fetch) と curl は `Origin` を付けない。 `Content-Type` は見ない:
 * 中の AI が curl で本文だけを送る使い方があり、 `Origin` の確認があれば見る必要が無い。
 */
export function requestRefusal(headers: IncomingHttpHeaders): "origin_not_allowed" | "host_not_allowed" | null {
  if (headers.origin !== undefined) return "origin_not_allowed";
  const name = (headers.host ?? "").replace(/:\d*$/u, "").toLowerCase();
  return LOCAL_HOSTS.has(name) ? null : "host_not_allowed";
}
