// Domain: registry-link
// lictor-link as it is meant to run: the real program, of an account of its own, asked and attacked by
// programs of other accounts. ctest does not run it, because it needs an administrator and more than
// one account: link-accounts.sh and link-accounts.ps1 do.
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/link/client.hpp"
#include "lictor/link/message.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"
#include "lictor/numeric.hpp"
#include "lictor/platform.hpp"
#include "link_fakes.hpp"
#include "run_as.hpp"

using lictor::tests::Access;
using lictor::tests::check;
using lictor::tests::Program;
namespace fs = std::filesystem;
namespace wire = lictor::link;

namespace {

constexpr const char* kClientSecret = "throwaway-client-secret";
constexpr const char* kReady = "lictor-link: ready";

std::string text_of(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void print(const std::string& line) { std::printf("%s\n", line.c_str()); }

// ---- what the programs of the other accounts do ----

// Plays a Lictor: one request over the link.
int ask(const std::vector<std::string>& args) {
    lictor::http::Request req;
    req.method = "POST";
    req.body = "{}";
    req.timeout_ms = 5'000;
    req.headers = {{"x-concordia-session-id", "lictor-a"}, {"x-concordia-session-secret", "s"}};
    try {
        const auto answer = wire::request_over_link({.registry = "registry", .pipe = args.at(0), .account = args.at(1)}, "/v1/sessions/lictor-a/event", req);
        print("answer " + std::to_string(answer.status) + " " + answer.body);
    } catch (const lictor::http::NetworkError& e) {
        print(std::string(e.maybe_sent ? "unknown " : "not sent ") + e.what());
    }
    return 0;
}

// Plays the AI that Lictor runs: tries to get at the link's files, process and pipe.
int attack(const std::vector<std::string>& args) {
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::ifstream in(args[i], std::ios::binary);
        print(fs::path(args[i]).filename().string() + (in.is_open() ? "=open" : "=refused"));
    }
    const auto pid = lictor::parse_int<long>(args.at(0));
    if (!pid) throw std::runtime_error("not a process id: " + args.at(0));
    for (const auto& line : lictor::tests::try_process(*pid)) print(line);
    for (const auto& line : lictor::tests::try_pipe(args.at(1))) print(line);
    return 0;
}

// Takes the link's name and waits for someone to say anything to it.
int squat(const std::vector<std::string>& args) {
    const auto listener = wire::listen_on(args.at(0), wire::account_of(args.at(1)).value_or(""));
    print("waiting");
    std::fflush(stdout);
    const auto stream = listener->accept();
    char byte = 0;
    const bool heard = stream && stream->read(&byte, 1, wire::Clock::now() + std::chrono::seconds(5));
    print(heard ? "heard something" : "heard nothing");
    return 0;
}

// ---- the test ----

class Stage {
public:
    Stage(std::string link_program, std::string self, std::string folder)
        : who(lictor::tests::test_accounts()), link_program_(std::move(link_program)), self_(std::move(self)), folder_(std::move(folder)),
          registry_keys_(lictor::tests::make_keys()), authority(own, registry_keys_, "lictor-id", kClientSecret), registry(registry_keys_, own, authority) {
        for (const auto& [name, account, access] : {std::tuple{"link", who.link, Access::owner_only}, {"run", who.link, Access::everyone_reads}, {"app", who.app, Access::owner_only}}) {
            fs::create_directory(at(name));
            lictor::tests::give(at(name), account, access);
        }
#ifdef _WIN32
        pipe = "lictor-link-test-" + lictor::str::uuid();
        app_pipe = pipe;
#else
        pipe = at("run/link.sock");
        app_pipe = at("app/link.sock");
#endif
        write_settings("link", who.link);
    }

    std::string at(const std::string& name) const { return (fs::path(folder_) / name).string(); }

    // The three files of a link, for an account.
    void write_settings(const std::string& folder, const std::string& account) const {
        const auto put = [&](const std::string& name, const std::string& text) {
            const std::string path = at(folder + "/" + name);
            std::ofstream(path, std::ios::binary) << text;
            lictor::tests::give(path, account, Access::owner_only);
            return path;
        };
        using lictor::Json;
        put("settings.json", lictor::js::stringify(Json::object({{"client", who.app},
                                                                 {"pipe", folder == "app" ? app_pipe : pipe},
                                                                 {"registry", Json::object({{"service", "registry"}, {"url", registry.url()}})},
                                                                 {"authority", Json::object({{"url", authority.url()}, {"keys", Json::array({authority.identity.fingerprint})}})},
                                                                 {"clientId", "lictor-id"},
                                                                 {"clientSecretFile", put("client-secret", std::string(kClientSecret) + "\n")},
                                                                 {"keyFile", put("key.pem", own.private_key)}})));
    }

    std::unique_ptr<Program> start_link(const std::string& output, const std::string& account, const std::string& folder = "link") const {
        return lictor::tests::run_as(account, {link_program_, "--config", at(folder + "/settings.json")}, at(output));
    }
    std::string run(const std::string& account, std::vector<std::string> args) {
        args.insert(args.begin(), self_);
        const std::string output = at("out-" + std::to_string(++runs_));
        const auto program = lictor::tests::run_as(account, args, output);
        const int code = program->wait(20'000);
        const std::string text = text_of(output);
        said += text;
        return code == 0 ? lictor::str::trim(text) : "ended with " + std::to_string(code) + ": " + text;
    }
    std::string ask_as(const std::string& account, const std::string& link_account) { return run(account, {"ask", pipe, wire::account_of(link_account).value_or("")}); }
    std::unique_ptr<Program> start_self(const std::string& account, std::vector<std::string> args, const std::string& output) const {
        args.insert(args.begin(), self_);
        return lictor::tests::run_as(account, args, at(output));
    }
    bool wait_for(const std::string& output, const std::string& text) const {
        for (int i = 0; i < 1'000; ++i) {
            if (text_of(at(output)).contains(text)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }
    // Once the credential is there; the link listens a little earlier.
    bool served() {
        for (int i = 0; i < 50; ++i) {
            if (ask_as(who.app, who.link).starts_with("answer 200 ")) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return false;
    }

    const lictor::tests::Accounts who;
    const lictor::tests::Keys own = lictor::tests::make_keys();

private:
    std::string link_program_;
    std::string self_;
    std::string folder_;
    int runs_ = 0;
    lictor::tests::Keys registry_keys_;

public:
    lictor::tests::FakeAuthority authority;
    lictor::tests::FakeRegistry registry;
    std::string pipe;
    std::string app_pipe;
    std::string said;  // all that the programs of the other accounts printed
};

bool all_refused(const std::string& lines) {
    bool any = false;
    for (const auto& line : lictor::str::split(lines, "\n")) {
        any = true;
        if (!lictor::str::trim(line).ends_with("=refused")) return false;
    }
    return any;
}

void show(const std::string& title, const std::string& lines) { std::printf("--- %s\n%s\n", title.c_str(), lines.c_str()); }

void test(Stage& stage) {
    const auto& who = stage.who;
    auto link = stage.start_link("link-1.log", who.link);
    check(stage.wait_for("link-1.log", kReady), "the link starts as its own account");
    check(stage.served(), "Lictor's account is served");

    const std::string stranger = stage.ask_as(who.other, who.link);
    show("another account asks", stranger);
    check(stranger.starts_with("not sent "), "another account is not");

    const std::string attacked = stage.run(who.app, {"attack", std::to_string(link->pid()), stage.pipe, stage.at("link/key.pem"), stage.at("link/client-secret"), stage.at("link/settings.json")});
    show("Lictor's account tries to get at the key", attacked);
    check(all_refused(attacked), "Lictor's account gets at neither the key nor the process");
    const std::string control = stage.run(who.link, {"attack", std::to_string(link->pid()), stage.app_pipe + "-none", stage.at("link/key.pem"), stage.at("link/client-secret")});
    check(control.starts_with("key.pem=open"), "the same try works for the link's own account, so it proves something");
    check(stage.served(), "the link still runs after that");

    const auto second = stage.start_link("link-2.log", who.link);
    check(second->wait(10'000) == 1 && stage.served() && stage.authority.sessions() == 1, "a second link ends before it takes the session, and the first goes on");
    show("a second link", text_of(stage.at("link-2.log")));

    link->kill();
    const auto started = std::chrono::steady_clock::now();
    const std::string dead = stage.ask_as(who.app, who.link);
    check(dead.starts_with("not sent ") && std::chrono::steady_clock::now() - started < std::chrono::seconds(8), "a killed link is told as such: " + dead);

    // The name is free now. Whoever takes it does not get to hear a session.
    auto thief = stage.start_self(who.app, {"squat", stage.app_pipe, who.app}, "thief.log");
    check(stage.wait_for("thief.log", "waiting"), "a program of Lictor's account takes the name");
    const std::string fooled = stage.run(who.app, {"ask", stage.app_pipe, wire::account_of(who.link).value_or("")});
    check(fooled.starts_with("not sent ") && thief->wait(10'000) == 0 && text_of(stage.at("thief.log")).contains("heard nothing"), "Lictor says nothing to it: " + fooled);

    link = stage.start_link("link-3.log", who.link);
    check(stage.wait_for("link-3.log", kReady) && stage.served(), "a new link takes over after a kill");
    link->kill();

    stage.write_settings("app", who.app);
    const auto same = stage.start_link("link-4.log", who.app, "app");
    check(same->wait(10'000) == 1 && text_of(stage.at("link-4.log")).contains("must run as another account"), "a link of Lictor's own account does not start");
    lictor::tests::give(stage.at("link/key.pem"), who.link, Access::everyone_reads);
    const auto open_key = stage.start_link("link-5.log", who.link);
    check(open_key->wait(10'000) == 1 && text_of(stage.at("link-5.log")).contains("settings.keyFile can be read by another account"), "nor one whose key others can read");

    std::string all = stage.said;
    for (int i = 1; i <= 5; ++i) all += text_of(stage.at("link-" + std::to_string(i) + ".log"));
    show("the link's log", text_of(stage.at("link-1.log")));
    bool leaked = all.contains(kClientSecret) || all.contains("own-token");
    for (const auto& token : stage.authority.issued()) leaked = leaked || all.contains(token);
    for (const auto& line : lictor::str::split(stage.own.private_key, "\n")) leaked = leaked || (line.size() > 8 && all.contains(line));
    check(!stage.authority.issued().empty() && !leaked, "no log and no answer holds the key, the secret or a credential");
}

}  // namespace

// NOLINTNEXTLINE(cpp-rules-C3.2): the same program plays the other accounts (ask, attack, squat), so its arguments pick the role (§C3.2)
int main(int argc, char** argv) {
    auto args = lictor::platform::args_utf8(argc, argv);
    try {
        const std::string role = args.empty() ? "" : args[0];
        if (role == "ask" || role == "attack" || role == "squat") {
            args.erase(args.begin());
            return role == "ask" ? ask(args) : role == "attack" ? attack(args) : squat(args);
        }
        if (args.size() != 3) {
            std::fputs("usage: lictor_link_accounts_test <lictor-link> <this program> <empty folder>\n", stderr);
            return 2;
        }
        if (const auto missing = lictor::tests::cannot_run_as(); !missing.empty()) {
            std::fputs(("lictor_link_accounts_test: " + missing + "\n").c_str(), stderr);
            return 2;
        }
        Stage stage(args[0], args[1], args[2]);
        test(stage);
    } catch (const std::exception& e) {
        std::fputs((std::string("lictor_link_accounts_test: ") + e.what() + "\n").c_str(), stderr);
        return 1;
    }
    std::printf("%d checks, %d failures\n", lictor::tests::g_checks.load(), lictor::tests::g_failures.load());
    return lictor::tests::g_failures == 0 ? 0 : 1;
}
