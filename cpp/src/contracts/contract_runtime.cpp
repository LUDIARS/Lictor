// Domain: native-runtime
#include "lictor/contracts/contract_runtime.hpp"

#include <map>
#include <mutex>
#include <regex>
#include <stdexcept>

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor::contract {

namespace np = node_path::native;

namespace {

constexpr const char* kActiveFile = "contracts.jsonl";
constexpr const char* kArchiveDir = "archive";
constexpr std::int64_t kDayOffsetMs = 9LL * 60 * 60 * 1000;  // JST
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

std::mutex g_mu;
std::map<std::string, std::string> g_confirmed_day;

std::string day_key(std::int64_t epoch_ms) { return rt::iso_from_ms(epoch_ms + kDayOffsetMs).substr(0, 10); }

int retention_days() {
    const auto raw = platform::getenv_utf8("AUGUR_CONTRACT_LOG_RETENTION_DAYS");
    if (!raw || str::trim(*raw).empty()) return 7;
    const auto n = str::to_number(*raw);
    if (!n || *n < 0 || *n != static_cast<double>(static_cast<long long>(*n))) return 7;
    return static_cast<int>(*n);
}

// Epoch ms of midnight UTC on "YYYY-MM-DD" (always day_key()'s own output).
std::int64_t parse_day_ms(const std::string& day) {
    const auto year = parse_int<int>(day.substr(0, 4)), month = parse_int<int>(day.substr(5, 2)),
               date = parse_int<int>(day.substr(8, 2));
    if (!year || !month || !date) throw std::invalid_argument("not a day: " + day);
    const int y = *year, m = *month, d = *date;
    // days_from_civil
    const int yy = y - (m <= 2);
    const int era = (yy >= 0 ? yy : yy - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(yy - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (static_cast<std::int64_t>(era) * 146097 + doe - 719468) * kDayMs;
}

void archive_day(const std::string& dir, const std::string& active, const std::string& day) {
    const std::string archive = np::join({dir, kArchiveDir});
    fsx::mkdirp(archive);
    const std::string claimed = np::join({archive, ".contracts-" + day + "." + std::to_string(proc::self_pid()) + "." +
                                                       std::to_string(rt::now_ms()) + ".part"});
    fsx::rename(active, claimed);  // the claim: ENOENT when another process won
    const std::string target = np::join({archive, "contracts-" + day + ".jsonl"});
    if (fsx::exists(target)) {
        fsx::append_text(target, fsx::read_bytes(claimed).value_or(""));
        fsx::remove_file(claimed);
    } else {
        try {
            fsx::rename(claimed, target);
        } catch (...) {
            fsx::append_text(target, fsx::read_bytes(claimed).value_or(""));
            fsx::remove_file(claimed);
        }
    }
}

void prune_archive(const std::string& dir, const std::string& today) {
    const std::string cutoff = rt::iso_from_ms(parse_day_ms(today) - retention_days() * kDayMs).substr(0, 10);
    static const std::regex name_re(R"(^\.?contracts-(\d{4}-\d{2}-\d{2})(?:\..*)?\.(?:jsonl|part)$)");
    for (const auto& name : fsx::list_dir(np::join({dir, kArchiveDir}))) {
        std::smatch m;
        if (std::regex_match(name, m, name_re) && m[1].str() < cutoff) fsx::remove_all(np::join({dir, kArchiveDir, name}));
    }
}

void rotate_if_stale(const std::string& dir, const std::string& active, const std::string& today) {
    if (g_confirmed_day[active] == today) return;
    const auto modified = fsx::mtime_ms(active);
    if (!modified) {
        g_confirmed_day[active] = today;
        return;
    }
    const std::string day = day_key(*modified);
    if (day < today) {
        try {
            archive_day(dir, active, day);
        } catch (...) {
            if (fsx::exists(active)) return;  // sharing violation: retry on the next write
        }
        prune_archive(dir, today);
    }
    g_confirmed_day[active] = today;
}

}  // namespace

std::string now_iso() { return rt::iso_now(); }

void record(const std::string& message, const Spec& spec, const std::string& observed_at, const std::string& phase,
            const std::optional<std::string>& reason) {
    try {
        std::lock_guard lock(g_mu);
        const auto env_dir = platform::getenv_utf8("VESTIGIUM_LOGS_DIR");
        const std::string dir = env_dir && !env_dir->empty() ? *env_dir : np::join({platform::current_dir(), "logs"});
        fsx::mkdirp(dir);
        const std::string active = np::join({dir, kActiveFile});
        const auto now = rt::now_ms();
        try {
            rotate_if_stale(dir, active, day_key(now));
        } catch (...) {
        }
        Json ctx = Json::object({{"contract", spec.contract_id}, {"id", spec.id}, {"where", spec.where}, {"observed_at", observed_at},
                                 {"phase", phase}});
        if (reason) ctx.set("reason", *reason);
        const Json line = Json::object({{"time", rt::iso_from_ms(now)}, {"msg", message}, {"ctx", ctx}});
        fsx::append_text(active, js::stringify(line) + "\n");
    } catch (...) {
        // Observation must never change the wrapped operation.
    }
}

}  // namespace lictor::contract
