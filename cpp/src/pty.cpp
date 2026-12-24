// Domain: native-runtime
// Shared part of the node-pty / process.stdin port (see lictor/pty.hpp):
// the StringDecoder-style chunker and the console listener registries.
#include "lictor/pty.hpp"

#include <map>
#include <mutex>
#include <utility>

#include "lictor/rt.hpp"
#include "lictor/text.hpp"
#include "pty_detail.hpp"

namespace lictor::pty {

namespace {

// Node's utf8CheckByte: 0 = ASCII, 2/3/4 = lead byte of that length,
// -1 = continuation byte, -2 = invalid.
int utf8_check_byte(unsigned char b) {
    if (b <= 0x7F) return 0;
    if ((b >> 5) == 0x06) return 2;
    if ((b >> 4) == 0x0E) return 3;
    if ((b >> 3) == 0x1E) return 4;
    return (b >> 6) == 0x02 ? -1 : -2;
}

// How many trailing bytes form an incomplete character (utf8CheckIncomplete).
std::size_t incomplete_tail(std::string_view buf) {
    const auto at = [&](std::size_t k) { return static_cast<unsigned char>(buf[k]); };
    if (buf.empty()) return 0;
    std::size_t j = buf.size() - 1;
    int nb = utf8_check_byte(at(j));
    if (nb >= 0) return nb > 1 ? 1 : 0;
    if (j == 0 || nb == -2) return 0;
    --j;
    nb = utf8_check_byte(at(j));
    if (nb >= 0) return nb > 2 ? 2 : 0;
    if (j == 0 || nb == -2) return 0;
    --j;
    nb = utf8_check_byte(at(j));
    if (nb >= 0) return nb > 3 ? 3 : 0;
    return 0;
}

std::string lossy(std::string_view bytes) { return encode_utf8(decode_utf8_lossy(bytes)); }

}  // namespace

std::string Utf8Chunker::push(std::string_view bytes) {
    std::string buf = std::move(held_);
    held_.clear();
    buf.append(bytes);
    const std::size_t tail = incomplete_tail(buf);
    held_ = buf.substr(buf.size() - tail);
    buf.resize(buf.size() - tail);
    return lossy(buf);
}

std::string Utf8Chunker::end() {
    std::string rest = std::move(held_);
    held_.clear();
    return lossy(rest);
}

}  // namespace lictor::pty

namespace lictor::console {

namespace {

struct Registry {
    std::mutex mu;
    ListenerId next_id = 1;
    std::map<ListenerId, std::function<void()>> resize;
    bool have_size = false;
    Size last{0, 0};
    std::function<void(std::string_view)> on_chunk;
    std::function<void()> on_end;
};

Registry& reg() {
    static Registry* r = new Registry();  // never destroyed: reader threads may outlive main
    return *r;
}

}  // namespace

ListenerId on_resize(std::function<void()> cb) {
    ListenerId id;
    {
        auto& r = reg();
        std::lock_guard lock(r.mu);
        id = r.next_id++;
        r.resize.emplace(id, std::move(cb));
        if (!r.have_size) {
            r.last = size();
            r.have_size = true;
        }
    }
    detail::start_resize_watcher();
    return id;
}

void off_resize(ListenerId id) {
    auto& r = reg();
    std::lock_guard lock(r.mu);
    r.resize.erase(id);
}

void read_stdin(std::function<void(std::string_view)> on_chunk, std::function<void()> on_end) {
    {
        auto& r = reg();
        std::lock_guard lock(r.mu);
        r.on_chunk = std::move(on_chunk);
        r.on_end = std::move(on_end);
    }
    detail::start_stdin_reader();
}

void stop_stdin() {
    auto& r = reg();
    std::lock_guard lock(r.mu);
    r.on_chunk = nullptr;
    r.on_end = nullptr;
}

namespace detail {

// tty.WriteStream._refreshSize: emit "resize" only when the size changed.
void emit_resize() {
    rt::JsScope js;
    std::vector<std::function<void()>> cbs;
    {
        auto& r = reg();
        std::lock_guard lock(r.mu);
        const Size now = size();
        if (r.have_size && now.cols == r.last.cols && now.rows == r.last.rows) return;
        r.last = now;
        r.have_size = true;
        for (const auto& [id, cb] : r.resize) cbs.push_back(cb);
    }
    for (const auto& cb : cbs) {
        try {
            cb();
        } catch (...) {
            rt::report_background_error("stdout resize handler");
        }
    }
}

void deliver_stdin(std::string_view chunk) {
    rt::JsScope js;
    std::function<void(std::string_view)> cb;
    {
        auto& r = reg();
        std::lock_guard lock(r.mu);
        cb = r.on_chunk;
    }
    if (!cb) return;
    try {
        cb(chunk);
    } catch (...) {
        rt::report_background_error("stdin data handler");
    }
}

void deliver_stdin_end() {
    rt::JsScope js;
    std::function<void()> cb;
    {
        auto& r = reg();
        std::lock_guard lock(r.mu);
        cb = r.on_end;
    }
    if (!cb) return;
    try {
        cb();
    } catch (...) {
        rt::report_background_error("stdin end handler");
    }
}

}  // namespace detail

}  // namespace lictor::console
