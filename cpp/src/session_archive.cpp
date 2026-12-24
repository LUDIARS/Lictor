// Domain: session-coordination
// src/session-archive.ts
#include "lictor/session_archive.hpp"

#include <miniz.h>

#include <algorithm>
#include <filesystem>
#include <regex>
#include <stdexcept>

#include "lictor/active_repos.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"
#include "lictor/rt.hpp"

// @implements spec/feature/session-shutdown.md

namespace lictor {

namespace np = node_path::native;

namespace {

void assert_safe_path_segment(const std::string& value, const std::string& label) {
    static const std::regex re(R"(^[a-zA-Z0-9._-]+$)", std::regex::ECMAScript);
    if (!std::regex_search(value, re)) throw std::runtime_error(label + " contains unsafe path characters");
}

void copy_file(const std::string& from, const std::string& to) {
    std::filesystem::copy_file(platform::to_fs_path(from), platform::to_fs_path(to),
                               std::filesystem::copy_options::overwrite_existing);
}

void copy_session_state_files(const std::string& archive_dir, const std::string& state_dir,
                              const std::string& session_id, const std::optional<std::string>& claude_session_id) {
    std::vector<std::string> sources{claude_session_state_path(state_dir, session_id),
                                     claude_transcript_state_path(state_dir, session_id)};
    if (claude_session_id && !claude_session_id->empty()) {
        sources.push_back(active_repos_path(state_dir, *claude_session_id));
    }
    std::vector<std::string> existing;
    for (const auto& path : sources) {
        if (fsx::exists(path)) existing.push_back(path);
    }
    if (existing.empty()) return;
    const std::string target_dir = np::join({archive_dir, "state"});
    fsx::mkdirp(target_dir);
    for (const auto& source : existing) copy_file(source, np::join({target_dir, np::basename(source)}));
}

bool archive_transcript(const std::optional<std::string>& transcript_path, const std::string& archive_dir) {
    if (!transcript_path || transcript_path->empty() || !fsx::exists(*transcript_path)) return false;
    const auto source = fsx::read_bytes(*transcript_path);
    if (!source) throw std::runtime_error("EACCES: permission denied, open '" + *transcript_path + "'");
    const CompressedTranscript result = compress_transcript_for_archive(*source);
    fsx::write_atomic(np::join({archive_dir, "transcript.jsonl.gz"}), result.data);
    return result.truncated;
}

}  // namespace

/**
 * session-end 後に残す transcript/state/meta のスナップショットを作る。
 * 元ファイルは provider がまだ handle を保持し得るため、移動せずコピーする。
 */
SessionArchiveResult archive_session_log(const SessionArchiveOptions& options) {
    assert_safe_path_segment(options.session_id, "session id");
    const std::int64_t ended_at = options.now_ms ? *options.now_ms : rt::now_ms();
    const std::string state_dir = options.state_dir ? *options.state_dir : resolve_active_repos_dir();
    const std::string workspace_root =
        options.workspace_root ? *options.workspace_root : np::resolve(platform::current_dir(), {state_dir, "..", ".."});
    const std::string ended_iso = rt::iso_from_ms(ended_at);
    const std::string day = ended_iso.substr(0, 10);
    const std::string archive_dir = np::join({workspace_root, "session-logs", "archive", day, options.session_id});
    fsx::mkdirp(archive_dir);

    const std::string session_state_path = claude_session_state_path(state_dir, options.session_id);
    const std::optional<std::string> claude_session_id =
        options.claude_session_id ? options.claude_session_id : read_claude_session_id(session_state_path);
    const std::string transcript_state_path = claude_transcript_state_path(state_dir, options.session_id);
    const std::optional<std::string> transcript_path =
        options.transcript_path ? options.transcript_path : read_claude_transcript_path(transcript_state_path);

    copy_session_state_files(archive_dir, state_dir, options.session_id, claude_session_id);

    const bool truncated = archive_transcript(transcript_path, archive_dir);
    Json repos = Json::array();
    for (const auto& repo : options.active_repos) repos.push_back(repo);
    const Json meta = Json::object({
        {"session_id", options.session_id},
        {"provider", options.meta.provider ? Json(*options.meta.provider) : Json()},
        {"persona", options.meta.persona ? *options.meta.persona : Json()},
        {"cwd", options.meta.cwd},
        {"active_repos", repos},
        {"started_at", options.meta.start_iso},
        {"ended_at", ended_iso},
        {"reason", options.reason},
        {"truncated", truncated},
    });
    fsx::write_atomic(np::join({archive_dir, "meta.json"}), js::stringify(meta, 2) + "\n");
    return {archive_dir, truncated};
}

std::string gzip_sync(std::string_view source) {
    std::string out;
    // RFC 1952 header: ID1 ID2 CM=deflate FLG=0 MTIME=0 XFL=0 OS
#ifdef _WIN32
    const char os_code = 0x0a;
#else
    const char os_code = 0x03;
#endif
    out.append({'\x1f', '\x8b', '\x08', '\0', '\0', '\0', '\0', '\0', '\0', os_code});

    mz_stream stream{};
    if (mz_deflateInit2(&stream, MZ_DEFAULT_LEVEL, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS, 8, MZ_DEFAULT_STRATEGY) != MZ_OK) {
        throw std::runtime_error("gzip: deflateInit failed");
    }
    struct Guard {
        mz_stream* s;
        ~Guard() { mz_deflateEnd(s); }
    } guard{&stream};

    constexpr std::size_t kInChunk = 64u * 1024 * 1024;
    constexpr std::size_t kOutChunk = 256u * 1024;
    std::string buf(kOutChunk, '\0');
    std::size_t offset = 0;
    mz_ulong crc = mz_crc32(0, nullptr, 0);
    for (;;) {
        const std::size_t n = std::min(kInChunk, source.size() - offset);
        const bool last = offset + n == source.size();
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): miniz の入力はバイト列 (§C2.5)
        const auto* in = reinterpret_cast<const unsigned char*>(source.data() + offset);
        crc = mz_crc32(crc, in, n);
        stream.next_in = in;
        stream.avail_in = static_cast<unsigned int>(n);
        const int flush = last ? MZ_FINISH : MZ_NO_FLUSH;
        for (;;) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): miniz の出力はバイト列 (§C2.5)
            stream.next_out = reinterpret_cast<unsigned char*>(buf.data());
            stream.avail_out = checked_narrow<unsigned int>(buf.size());
            const int ret = mz_deflate(&stream, flush);
            out.append(buf.data(), buf.size() - stream.avail_out);
            if (ret == MZ_STREAM_END) break;
            if (ret != MZ_OK && ret != MZ_BUF_ERROR) throw std::runtime_error("gzip: deflate failed");
            if (!last && stream.avail_in == 0 && stream.avail_out != 0) break;
            if (ret == MZ_BUF_ERROR && stream.avail_out != 0) throw std::runtime_error("gzip: deflate stalled");
        }
        offset += n;
        if (last) break;
    }
    // Trailer: CRC32 and ISIZE (input length mod 2^32), little endian.
    const auto put32 = [&out](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    put32(static_cast<std::uint32_t>(crc));
    put32(static_cast<std::uint32_t>(source.size() & 0xFFFFFFFFu));
    return out;
}

CompressedTranscript compress_transcript_for_archive(std::string_view source, std::size_t max_compressed_bytes,
                                                     std::size_t retained_edge_bytes) {
    std::string compressed = gzip_sync(source);
    if (compressed.size() <= max_compressed_bytes) return {std::move(compressed), false};
    std::string retained;
    retained.reserve(std::min(source.size(), retained_edge_bytes) * 2 + 1);
    retained.append(source.substr(0, std::min(source.size(), retained_edge_bytes)));
    retained.push_back('\n');
    const std::size_t tail_start = source.size() > retained_edge_bytes ? source.size() - retained_edge_bytes : 0;
    retained.append(source.substr(tail_start));
    return {gzip_sync(retained), true};
}

}  // namespace lictor
