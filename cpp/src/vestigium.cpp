// Domain: session-coordination
// src/vestigium.ts
#include "lictor/vestigium.hpp"

#include <exception>
#include <stdexcept>

#include "lictor/jsutil.hpp"
#include "lictor/platform.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

bool is_js_space(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 || c == 0xFEFF;
}

std::string one_line_reason(const std::string& message) {
    std::u32string in = decode_utf8_lossy(message);
    std::u32string out;
    bool in_space = false;
    for (char32_t c : in) {
        if (c <= 0x1F || c == 0x7F) c = U' ';
        if (is_js_space(c)) {
            if (!in_space) out.push_back(U' ');
            in_space = true;
        } else {
            out.push_back(c);
            in_space = false;
        }
    }
    return str::slice_units(str::trim(encode_utf8(out)), 500);
}

VestigiumModule default_load() { throw std::runtime_error("Cannot find package '@ludiars/vestigium'"); }

}  // namespace

void install_vestigium_best_effort(const std::function<VestigiumModule()>& load) {
    try {
        const VestigiumModule module = load ? load() : default_load();
        if (!module.install) throw std::runtime_error("module.install is not a function");
        module.install({"lictor", true, false});
    } catch (...) {
        const auto debug = platform::getenv_utf8("LICTOR_DEBUG");
        if (debug && *debug == "1") {
            std::string message;
            try {
                throw;
            } catch (const std::exception& e) {
                message = e.what();
            } catch (...) {
                message = "unknown error";
            }
            const std::string reason = one_line_reason(message);
            platform::write_fd(2, "[lictor] Vestigium unavailable; continuing without log capture: " + reason + "\n");
        }
    }
}

}  // namespace lictor
