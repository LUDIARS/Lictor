// Domain: context-injection
// src/startup-inject-gate.ts
#include "lictor/startup_inject_gate.hpp"

#include <algorithm>
#include <deque>
#include <memory>

#include "lictor/contracts/contract_runtime.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

// 保留できる inject の上限。 超えた分は古いものから捨てて知らせる。
constexpr std::size_t kMaxHeld = 20;
// 確認画面検出のために保持する直近出力の上限 (UTF-16 units)。
constexpr std::size_t kOutputTailChars = 32'768;

bool is_js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

// .replace(/\x1b\][^\x07]*(?:\x07|\x1b\\)/gu, "")
std::string strip_osc(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == ']') {
            std::size_t end = std::string::npos;
            const std::size_t bel = s.find('\x07', i + 2);
            if (bel != std::string::npos) {
                end = bel + 1;  // greedy [^\x07]* stops at the first BEL, which terminates
            } else {
                const std::size_t st = s.rfind("\x1b\\");
                if (st != std::string::npos && st >= i + 2) end = st + 2;
            }
            if (end != std::string::npos) {
                i = end;
                continue;
            }
        }
        out += s[i++];
    }
    return out;
}

// .replace(/\x1b\[[0-?]*[ -/]*[@-~]/gu, " ")
std::string fold_csi(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
            std::size_t j = i + 2;
            while (j < s.size() && s[j] >= 0x30 && s[j] <= 0x3F) ++j;
            while (j < s.size() && s[j] >= 0x20 && s[j] <= 0x2F) ++j;
            if (j < s.size() && s[j] >= 0x40 && s[j] <= 0x7E) {
                out += ' ';
                i = j + 1;
                continue;
            }
        }
        out += s[i++];
    }
    return out;
}

// .replace(/[\x00-\x1f\x7f]+/gu, " ").replace(/\s+/gu, " ")
std::string fold_controls_and_spaces(const std::string& s) {
    std::u32string out;
    bool in_run = false;
    for (char32_t c : decode_utf8_lossy(s)) {
        if (c <= 0x1F || c == 0x7F || is_js_space(c)) {
            if (!in_run) out.push_back(U' ');
            in_run = true;
        } else {
            out.push_back(c);
            in_run = false;
        }
    }
    return encode_utf8(out);
}

// s.slice(-n) in UTF-16 units.
std::string tail_units(const std::string& s, std::size_t n) {
    std::size_t units = 0;
    std::size_t i = s.size();
    while (i > 0) {
        std::size_t start = i - 1;
        while (start > 0 && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
        const std::size_t w = (static_cast<unsigned char>(s[start]) >= 0xF0) ? 2 : 1;
        if (units + w > n) break;
        units += w;
        i = start;
    }
    return s.substr(i);
}

std::optional<std::string> resolve_raw(const std::string& plain, const std::optional<std::string>& previous) {
    auto last = [&](const char* needle) -> long long {
        const auto p = plain.rfind(needle);
        return p == std::string::npos ? -1 : static_cast<long long>(p);
    };
    const long long mcp = last("New MCP server found in");
    const long long trust_option = last("Yes, I trust this folder");
    long long trust = -1;
    if (trust_option >= 0 &&
        plain.rfind("Quick safety check:", static_cast<std::size_t>(trust_option)) != std::string::npos) {
        trust = trust_option;
    }
    const long long composer = std::max(last("? for shortcuts"), last("(shift+tab to cycle)"));
    if (composer > std::max(mcp, trust)) return std::nullopt;
    if (mcp > trust) return std::string("mcp-server-approval");
    if (trust >= 0) return std::string("workspace-trust");
    return previous;
}

// src/contracts/startup-dialog.contract.ts (post)
contract::Verdict startup_dialog_post(const std::optional<std::string>& result, const std::string& plain,
                                      const std::optional<std::string>& previous) {
    // [...plain.matchAll(/New MCP server found in|\? for shortcuts|\(shift\+tab to cycle\)/gu)].at(-1)
    long long latest_index = -1;
    std::string latest_text;
    for (const char* needle : {"New MCP server found in", "? for shortcuts", "(shift+tab to cycle)"}) {
        const auto p = plain.rfind(needle);
        if (p != std::string::npos && static_cast<long long>(p) > latest_index) {
            latest_index = static_cast<long long>(p);
            latest_text = needle;
        }
    }
    const auto to_ll = [](std::size_t p) { return p == std::string::npos ? -1LL : static_cast<long long>(p); };
    const long long trust_option = to_ll(plain.rfind("Yes, I trust this folder"));
    const long long trust_heading = to_ll(plain.find("Quick safety check:"));
    if (trust_heading >= 0 && trust_option > trust_heading && trust_option > latest_index) {
        return result == std::optional<std::string>("workspace-trust") ? contract::Verdict{}
                                                                        : "trust dialog was not held";
    }
    if (latest_index >= 0 && latest_text == "New MCP server found in") {
        return result == std::optional<std::string>("mcp-server-approval") ? contract::Verdict{}
                                                                            : "MCP dialog was not held";
    }
    if (!previous) return {};
    const std::optional<std::string> expected = latest_index < 0 ? previous : std::nullopt;
    return result == expected ? contract::Verdict{} : "dialog state changed without composer evidence";
}

}  // namespace

std::string plain_terminal_text(const std::string& output) {
    return fold_controls_and_spaces(fold_csi(strip_osc(output)));
}

std::optional<std::string> detect_startup_dialog(const std::string& provider_name, const std::string& output,
                                                 const std::optional<std::string>& previous) {
    if (provider_name != "claude") return std::nullopt;
    return resolve_startup_dialog(plain_terminal_text(output), previous);
}

/** @implements SPEC-SESSION-EVENT-HOLD */
std::optional<std::string> resolve_startup_dialog(const std::string& plain, const std::optional<std::string>& previous) {
    return contract::observe<std::optional<std::string>>(
        {"C-20", "57e8bf0e", "src/startup-inject-gate.ts:91"}, {}, [&] { return resolve_raw(plain, previous); },
        [&](const std::optional<std::string>& result) { return startup_dialog_post(result, plain, previous); });
}

bool session_start_observed_since(const std::string& state_path, std::int64_t since_ms) {
    const auto size = fsx::file_size(state_path);
    const auto mtime = fsx::mtime_ms(state_path);
    return size && mtime && *size > 0 && *mtime >= since_ms - 1000;
}

bool hold_answer_until_ready(const StartupInjectGate& gate, const std::string& text, bool is_tui_question) {
    if (gate.is_open() || is_tui_question) return false;
    gate.submit(text, std::string("concordia-question-answer"));
    return true;
}

StartupInjectGate create_startup_inject_gate(StartupInjectGateOptions opts) {
    struct Item {
        std::string text;
        InjectSource source;
    };
    struct State {
        StartupInjectGateOptions opts;
        int long_hold_ms = 0;
        std::deque<Item> held;
        bool saw_output = false;
        bool open = false;
        bool stopped = false;
        std::optional<std::int64_t> first_held_at;
        bool long_hold_reported = false;
        std::string output_tail;
        std::optional<std::string> startup_dialog;
        std::optional<std::int64_t> dialog_since;
        bool dialog_reported = false;
        std::optional<rt::TimerId> poll_timer;
        std::optional<rt::TimerId> settle_timer;

        void log(const std::string& msg) const {
            if (opts.log) opts.log(msg);
        }
        void drop(const std::string& reason, const Item& item) {
            log("startup inject gate: dropped inject (reason=" + reason + ")");
            try {
                if (opts.on_drop) opts.on_drop({reason, item.source, str::utf16_length(item.text)});
            } catch (...) {
                /* 通知は best-effort。 */
            }
        }
        void flush() {
            settle_timer.reset();
            if (stopped) return;
            open = true;
            if (poll_timer) {
                rt::clear_timer(*poll_timer);
                poll_timer.reset();
            }
            if (opts.on_open) opts.on_open();
            std::deque<Item> items;
            items.swap(held);
            if (!items.empty()) {
                log("startup inject gate: TUI ready; releasing " + std::to_string(items.size()) + " held inject(s)");
            }
            for (const auto& item : items) {
                try {
                    opts.deliver(item.text, item.source);
                } catch (const std::exception& error) {
                    log(std::string("startup inject gate: deliver failed: ") + error.what());
                    drop("delivery_failed", item);
                } catch (...) {
                    log("startup inject gate: deliver failed: undefined");
                    drop("delivery_failed", item);
                }
            }
        }
    };
    auto s = std::make_shared<State>();
    if (!opts.now) opts.now = [] { return rt::now_ms(); };
    const int poll_ms = opts.poll_ms && *opts.poll_ms > 0 ? *opts.poll_ms : 250;
    s->long_hold_ms = opts.long_hold_ms.value_or(0);
    s->opts = std::move(opts);

    std::weak_ptr<State> weak = s;
    auto check = [weak] {
        auto s = weak.lock();
        if (!s) return;
        if (s->stopped || s->open || s->settle_timer) return;
        if (s->first_held_at && !s->long_hold_reported && s->long_hold_ms > 0 &&
            s->opts.now() - *s->first_held_at >= s->long_hold_ms) {
            s->long_hold_reported = true;
            const StartupLongHold info{s->held.size(), s->opts.now() - *s->first_held_at, s->startup_dialog};
            s->log("startup inject gate: " + std::to_string(info.held) + " inject(s) held " +
                   std::to_string(info.waited_ms) + "ms; TUI not ready" +
                   (info.dialog ? " (startup dialog: " + *info.dialog + ")" : std::string()));
            try {
                if (s->opts.on_long_hold) s->opts.on_long_hold(info);
            } catch (...) {
                /* 通知は best-effort。 */
            }
        }
        if (!s->startup_dialog) s->dialog_since.reset();
        else if (!s->dialog_since) s->dialog_since = s->opts.now();
        if (s->dialog_since && !s->dialog_reported && s->long_hold_ms > 0 && s->opts.now() - *s->dialog_since >= s->long_hold_ms) {
            s->dialog_reported = true;
            if (s->opts.on_dialog_stands) s->opts.on_dialog_stands();
        }
        if (s->startup_dialog || !s->saw_output) return;
        bool booted = false;
        try {
            booted = s->opts.is_booted();
        } catch (...) {
            booted = false;
        }
        if (!booted) return;
        s->settle_timer = rt::set_timeout(std::max(0, s->opts.settle_ms), [weak] {
            if (auto s = weak.lock()) s->flush();
        });
    };
    s->poll_timer = rt::set_interval(poll_ms, check);

    StartupInjectGate gate;
    gate.submit = [s](const std::string& text, const InjectSource& source) {
        if (s->stopped) {
            s->drop("session_ending", {text, source});
            return;
        }
        if (s->open) {
            s->opts.deliver(text, source);
            return;
        }
        if (s->held.size() >= kMaxHeld) {
            const Item oldest = s->held.front();
            s->held.pop_front();
            s->drop("hold_queue_full", oldest);
        }
        s->held.push_back({text, source});
        if (!s->first_held_at) s->first_held_at = s->opts.now();
        s->log("startup inject gate: holding inject until TUI is ready (held=" + std::to_string(s->held.size()) + ")");
    };
    gate.note_output = [s](const std::string& data) {
        if (s->open || s->stopped) return;
        s->saw_output = true;
        if (s->opts.provider_name != "claude") return;
        s->output_tail = tail_units(s->output_tail + data, kOutputTailChars);
        s->startup_dialog = detect_startup_dialog(s->opts.provider_name, s->output_tail, s->startup_dialog);
        if (s->startup_dialog && s->settle_timer) {
            rt::clear_timer(*s->settle_timer);
            s->settle_timer.reset();
        }
    };
    gate.is_open = [s] { return s->open; };
    gate.stop = [s] {
        s->stopped = true;
        std::deque<Item> items;
        items.swap(s->held);
        for (const auto& item : items) s->drop("session_ending", item);
        if (s->poll_timer) rt::clear_timer(*s->poll_timer);
        if (s->settle_timer) rt::clear_timer(*s->settle_timer);
        s->poll_timer.reset();
        s->settle_timer.reset();
    };
    return gate;
}

}  // namespace lictor
