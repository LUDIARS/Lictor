// Domain: local-agent
// src/local-agent/repl.ts
#include "lictor/local_agent/repl.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "lictor/jsutil.hpp"
#include "lictor/local_agent/compaction.hpp"
#include "lictor/local_agent/hooks.hpp"
#include "lictor/local_agent/ollama.hpp"
#include "lictor/local_agent/transcript.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"
#include "lictor/text.hpp"

namespace lictor::local_agent {

namespace {

const char* const kHelp =
    "コマンド:\n"
    "  /compact   会話を要約して文脈を畳む (手動)\n"
    "  /tokens    現在の推定トークン量を表示\n"
    "  /help      このヘルプ\n"
    "  /exit /quit  終了";

void write_out(const std::string& s) { platform::write_stdout(s); }

// The readline interface: a stdin line reader whose delivery can be paused.
struct Repl : std::enable_shared_from_this<Repl> {
    LocalAgentConfig cfg;
    OllamaClientOptions opts;
    std::string path;
    HookMap hooks;
    std::string cwd;
    std::vector<ChatMessage> messages;
    bool busy = false;
    std::deque<std::string> queue;
    bool closed = false;
    rt::Deferred<int> done;
    std::string prompt_text = "\n> ";

    std::mutex pause_mu;
    std::condition_variable pause_cv;
    bool paused = false;

    void set_paused(bool p) {
        {
            std::lock_guard lock(pause_mu);
            paused = p;
        }
        pause_cv.notify_all();
    }
    void pause() { set_paused(true); }
    void resume() { set_paused(false); }
    // rl.prompt() also resumes a paused interface.
    void prompt() {
        if (closed) return;
        resume();
        write_out(prompt_text);
    }
    void close() {
        if (closed) return;
        closed = true;
        set_paused(false);
        write_out("\n(セッション終了)\n");
        done.resolve(0);
    }

    std::string summarize(std::span<const ChatMessage> to_summarize) {
        OllamaClientOptions o = opts;
        o.max_tokens = std::min(opts.max_tokens, 1024.0);
        return chat(build_summary_messages(to_summarize), o);
    }

    void do_compact() {
        const std::size_t before = messages.size();
        const CompactionResult r = compact(messages, {cfg.context_tokens, cfg.compact_ratio, cfg.keep_recent},
                                           [this](std::span<const ChatMessage> m) { return summarize(m); });
        if (r.dropped <= 0) {
            write_out("(畳む対象がありません)\n");
            return;
        }
        messages = r.messages;
        append_compaction(path, r.summary, r.dropped);
        write_out("(コンパクション: " + str::num(r.dropped) + " 件を要約に畳みました。" + std::to_string(before) + "→" +
                  std::to_string(messages.size()) + " メッセージ)\n");
    }

    // One generation cycle (busy and pause are already set by dispatch).
    void handle_prompt_body(const std::string& line) {
        try {
            // UserPromptSubmit hook → additionalContext を system に足す
            std::string extra;
            try {
                extra = run_hooks("UserPromptSubmit", {cfg.session_id, cwd, line}, hooks);
            } catch (...) {
                extra.clear();
            }
            if (!extra.empty()) {
                const std::string ctx_msg = "[hook:UserPromptSubmit]\n" + extra;
                messages.push_back({"system", ctx_msg});
                append_message(path, "system", ctx_msg);
            }

            messages.push_back({"user", line});
            append_message(path, "user", line);

            std::string answer;
            try {
                answer = chat_stream(messages, opts, [](const std::string& t) { write_out(t); });
            } catch (const std::exception& e) {
                write_out(std::string("\n[エラー] ") + e.what() + "\n");
            }
            write_out("\n");
            if (!answer.empty()) {
                messages.push_back({"assistant", answer});
                append_message(path, "assistant", answer);
            }

            try {
                run_hooks("Stop", {cfg.session_id, cwd, std::nullopt}, hooks);
            } catch (...) {
            }

            if (should_compact(messages, {cfg.context_tokens, cfg.compact_ratio, cfg.keep_recent})) {
                try {
                    do_compact();
                } catch (const std::exception& e) {
                    write_out(std::string("\n(コンパクション失敗: ") + e.what() + ")\n");
                }
            }
        } catch (...) {
            busy = false;
            resume();
            pump();
            throw;
        }
        busy = false;
        resume();
        pump();
    }

    void dispatch(const std::string& line) {
        if (line == "/exit" || line == "/quit") {
            close();
            return;
        }
        if (line == "/help") {
            write_out(std::string(kHelp) + "\n");
            return;
        }
        if (line == "/tokens") {
            double est = 0;
            for (const auto& m : messages) est += 4 + static_cast<double>(str::utf16_length(m.content));
            write_out("(推定 ~" + str::num(est) + " 文字相当 / " + std::to_string(messages.size()) + " メッセージ)\n");
            return;
        }
        // void handlePrompt(line): its synchronous prefix runs now.
        busy = true;
        pause();
        rt::spawn([self = shared_from_this(), line] { self->handle_prompt_body(line); });
    }

    void pump() {
        while (!busy) {
            if (queue.empty()) {
                prompt();
                return;
            }
            const std::string next = queue.front();
            queue.pop_front();
            dispatch(next);
        }
    }

    void on_line(const std::string& raw) {
        const std::string line = str::trim(raw);
        if (line.empty()) {
            if (!busy) prompt();
            return;
        }
        if (busy) {
            queue.push_back(line);
            write_out("\n(生成中につきキューに追加 — 待ち " + std::to_string(queue.size()) + " 件)\n");
            return;
        }
        queue.push_back(line);
        pump();
    }

    // Deliver one input line once the interface is not paused.
    void deliver(const std::string& bytes) {
        {
            rt::Await a;
            std::unique_lock lock(pause_mu);
            pause_cv.wait(lock, [&] { return !paused; });
        }
        if (closed) return;
        on_line(encode_utf8(decode_utf8_lossy(bytes)));
    }

    // Reader thread: lines end at \n, \r or \r\n (readline's rule); EOF closes.
    static void read_loop(std::shared_ptr<Repl> self) {
        std::string line;
        bool last_cr = false;
        char buf[4096];
        for (;;) {
#ifdef _WIN32
            const int n = ::_read(0, buf, sizeof buf);
#else
            const auto n = ::read(0, buf, sizeof buf);
#endif
            if (n <= 0) break;
            for (int i = 0; i < static_cast<int>(n); ++i) {
                const char c = buf[i];
                if (c == '\n' && last_cr) {
                    last_cr = false;
                    continue;
                }
                last_cr = c == '\r';
                if (c == '\n' || c == '\r') {
                    rt::JsScope js;
                    self->deliver(line);
                    line.clear();
                    if (self->closed) return;
                } else {
                    line.push_back(c);
                }
            }
        }
        rt::JsScope js;
        if (!line.empty()) self->deliver(line);
        self->close();
    }
};

}  // namespace

void run_repl(const LocalAgentConfig& cfg) {
    auto r = std::make_shared<Repl>();
    r->cfg = cfg;
    r->opts = OllamaClientOptions{cfg.base_url, cfg.model, cfg.api_key, cfg.max_tokens, cfg.timeout_ms};
    r->path = transcript_path(cfg.sessions_dir, cfg.session_id);
    r->hooks = load_hooks(cfg.hooks_path);
    r->cwd = platform::current_dir();

    // messages: [persona system?, ...復元した live working set]
    if (!cfg.system.empty()) r->messages.push_back({"system", cfg.system});
    for (auto& m : load_live_messages(r->path)) r->messages.push_back(std::move(m));

    write_out("Local LLM (" + cfg.model + " @ " + cfg.base_url + ")  —  /help でコマンド\n");
    const auto resumed = std::count_if(r->messages.begin(), r->messages.end(),
                                       [](const ChatMessage& m) { return m.role != "system"; });
    if (resumed > 0) write_out("(" + std::to_string(resumed) + " 件の会話を復元しました)\n");

    try {
        run_hooks("SessionStart", {cfg.session_id, r->cwd, std::nullopt}, r->hooks);
    } catch (...) {
    }

    r->prompt();
    std::thread([r] { Repl::read_loop(r); }).detach();
    r->done.get();
}

}  // namespace lictor::local_agent
