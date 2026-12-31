// Domain: test-support
#pragma once
#include "link_folder.hpp"
#include <stdexcept>
#include "lictor/delivery_guard.hpp"

namespace lictor::tests {
struct DeliveryFixture {
    Folder folder;
    // The ledger is not opened through a link, and the temporary folder of macOS is one.
    std::string path = (std::filesystem::canonical(folder.file("")) / "receipts.db").string();
    DeliveryFixture() {
        if (!initialize_delivery_ledger(path))
            throw std::runtime_error("cannot provision the test ledger");
    }
};

inline DeliveryPermit fixture_permit(std::string session, std::string provider, std::string delivery, std::string text) {
    return {session, "owner-A", provider, "project-A", "aa5c1d8a-31df-42ea-9400-d4b09805a139", delivery, text, "", true, true};
}
inline Json fixture_input(const DeliveryPermit &p) {
    return Json::object({{"type", "session.inject"},
                         {"target_session_id", p.session},
                         {"owner_id", p.owner},
                         {"provider", p.provider},
                         {"project_id", p.project},
                         {"conversation_id", p.conversation},
                         {"delivery_id", p.delivery},
                         {"text", p.text}});
}
} // namespace lictor::tests
