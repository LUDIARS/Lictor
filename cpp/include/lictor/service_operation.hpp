// Domain: session-coordination
#pragma once
// Start, stop or restart a service for this session: declare the test to Concordia, have Excubitor do it,
// then drop the declaration (spec/interface/sidecar-work.md, work.service.operate).
#include <functional>
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/process.hpp"

namespace lictor {

struct ServiceOperation {
    std::string session_id;
    std::string service_code;
    std::string action;  // start | stop | restart
    std::optional<std::string> note;
    std::optional<std::string> branch;
};

struct ServiceOperationTimes {
    int operate_ms = 31 * 60 * 1000;    // Excubitor gives a build 30 minutes
    int release_window_ms = 30 * 1000;  // Concordia may be the service that restarts
    int release_retry_ms = 1000;
};

// CONCORDIA_EXCUBITOR_URL, else EXCUBITOR_URL, else this PC's default; without a trailing slash.
std::string excubitor_base_url(const proc::Env& env);

// Told as the operation goes on. Each is optional.
struct ServiceOperationWatch {
    std::function<void(bool recorded)> claimed;             // Excubitor is asked next
    std::function<void(const Json& so_far)> releasing;      // the answer without `claim`; the declaration is dropped next
};

// {ok, reason?, conflicts?, control?, claim?}. Blocks until the service has answered; never throws for a
// failure of Concordia or Excubitor.
Json operate_service(ConcordiaClient& concordia, const std::string& excubitor_url, const ServiceOperation& operation,
                     const ServiceOperationTimes& times = {}, const ServiceOperationWatch& watch = {});

}  // namespace lictor
