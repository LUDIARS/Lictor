// Domain: session-coordination
#pragma once
// src/report-append-error.ts
#include <stdexcept>
#include <string>

namespace lictor {

class ReportNotFoundError : public std::runtime_error {
public:
    ReportNotFoundError() : std::runtime_error("report_not_found") {}
};
bool is_missing_report_response(int status, const std::string& text);

}  // namespace lictor
