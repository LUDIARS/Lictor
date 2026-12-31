"""Fail closed on missing CTest results. Never publish JUnit stdout or failure text."""
import json
import os
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


def expected():
    # Independent of CMake registration: dropping a case must fail the job.
    operations = ["0501", "0502", "0503"] + [f"09{i:02x}" for i in range(1, 16)]
    for side in ("request", "response"):
        for op in operations:
            detail = "contract=1 decoded"
            if side == "response":
                detail = {"0501": "session opened", "0502": "credential accepted",
                          "0503": "revision adopted", "090e": "200 seq=7 messages[1]"}.get(op, "200 reply")
            if op in ("0903", "0905"):
                detail += " current_task" if op == "0903" else " lictor.inject.dropped"
            if op == "0907":
                detail += " 300000-byte text + suffix"
            yield side + "." + op, "WSS", "positive", detail
        for case, result in (("fragment", "reassembled requestId=413 endStream"),
                             ("order", "out-of-order rejected"), ("duplicate", "duplicate rejected"),
                             ("timeout", "incomplete expired"), ("crc", "CRC rejected"),
                             ("zero-id", "zero requestId rejected"), ("limit", "oversize rejected"),
                             ("length", "invalid length rejected")):
            yield side + "." + case, "fixture", "positive" if case == "fragment" else "negative", result
    errors = ("400 invalid", "401 unauthenticated", "400 invalid", "404 not_found",
              "409 conflict", "429 busy", "503 unavailable")
    for i, status in enumerate(errors, 1):
        yield f"response.error-090{i}", "WSS", "negative", f"0x090{i} -> {status}" + (" one renewal" if i == 2 else "")
    yield "request.unknown", "WSS", "negative", "unknown route and overflow: 404 not_served, zero registry calls"
    yield "request.invalid-auth", "WSS", "negative", "open denied, zero registry calls"
    yield "response.bad-messages", "WSS", "negative", "wrong type: outcome unknown"
    yield "response.bad-reply", "WSS", "negative", "wrong type: outcome unknown"
    yield "response.duplicate-answer", "WSS", "negative", "second finish rejected"
    yield "both.parallel", "WSS", "positive", "reverse replies matched to 0903 and 0905"
    yield "both.expired", "WSS", "negative", "renewal, two accepted calls, one session"
    yield "both.reconnect", "WSS", "negative", "lost reply, reconnect succeeds, no replay"
    for case, detail in (
        ("request.direct", "direct available: no fallback"),
        ("request.unapproved", "unapproved or missing adapter denied"),
        ("request.mismatch", "foreign or null fields denied before reservation"),
        ("response.no-ledger", "missing ledger refused"),
        ("response.replayed", "identical delivery suppressed"),
        ("response.conflict", "same delivery, changed text refused"),
        ("response.changed-pin", "session owner/provider/project/conversation change refused"),
        ("both.restart", "committed before process exit; replay suppressed"),
        ("both.concurrent", "one reservation and one duplicate"),
    ):
        yield case, "fixture", "negative", detail
    yield "both.v3", "TLS", "negative", "v4 TLS1.3 control, v3 ALPN rejected"


def report(source, destination):
    try:
        cases = ET.parse(source).findall(".//testcase")
    except (OSError, ET.ParseError):
        cases = []
    rows = []
    for name, transport, category, detail in expected():
        case = "sfpc4." + name
        matches = [item for item in cases if item.get("name") == case]
        status = "missing" if not matches else "duplicate"
        if len(matches) == 1:
            item = matches[0]
            ran = item.get("status") == "run" and not any(item.find(e) is not None for e in ("failure", "error", "skipped"))
            verified = (item.findtext("system-out") or "").splitlines().count("SFPC4_VERIFIED " + name) == 1
            status = "pass" if ran and verified else "failed-or-unverified"
        rows.append(dict(case=case, transport=transport, category=category, status=status,
                         verified=detail if status == "pass" else None))
    names = {r["case"] for r in rows}
    extra = sum(1 for c in cases if c.get("name", "").startswith("sfpc4.") and c.get("name") not in names)
    required = {}
    for suite in ("lictor_tests", "lictor_registry_tests"):
        items = [item for item in cases if item.get("name") == suite]
        required[suite] = (len(items) == 1 and items[0].get("status") == "run"
                           and not any(items[0].find(e) is not None for e in ("failure", "error", "skipped")))
        if suite == "lictor_registry_tests" and required[suite]:
            required[suite] = (items[0].findtext("system-out") or "").splitlines().count("SFPC4_OBSERVATION_VERIFIED") == 1
    ok = all(required.values()) and not extra and len(names) == len(rows) == 77 and all(r["status"] == "pass" for r in rows)
    lines = ["### SFPC v4 / Lictor", "", "|CTest|Mode|Status|Verified result|", "|---|---|---|---|"]
    for row in rows:
        lines.append("|{case}|{transport}|{status}|{verified}|".format(**row))
    lines.append(f"\nUnexpected cases: {extra}")
    lines.extend(f"- {key} passed = {value}" for key, value in required.items())
    summary = "\n".join(lines) + "\n"
    print(summary)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf8") as stream:
            stream.write(summary)
    payload = dict(passed=ok, required=required, unexpected=extra, results=rows)
    Path(destination).write_text(json.dumps(payload, indent=2) + "\n", encoding="utf8")
    if os.environ.get("GITHUB_REF", "").startswith("refs/tags/"):
        print(json.dumps(payload))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(report(*sys.argv[1:]))
