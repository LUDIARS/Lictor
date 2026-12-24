// Domain: bridge-attach
#include "lictor/attach/attach_reactor.hpp"

#include "lictor/event_reactor.hpp"

namespace lictor::attach {

std::function<void(const Json&)> create_attach_dispatch(std::shared_ptr<SidecarContext> ctx, MailboxPaths mailbox,
                                                        std::function<void(const std::string&)> log) {
    auto post = [mailbox, log](const std::string& text, const std::optional<std::string>& source,
                               const std::string& label) {
        try {
            if (post_mail(mailbox, text, source))
                log("posted " + label + " to mailbox (source=" + source.value_or("unknown") +
                    ", chars=" + std::to_string(str::utf16_length(text)) + ")");
        } catch (const std::exception& e) {
            log("failed to post " + label + " to mailbox (" + e.what() + ")");
        }
    };
    return [ctx, post](const Json& message) {
        ReactorContext rc;
        rc.meta = &ctx->meta;
        rc.title_state = &ctx->title_state;
        rc.notify_state = &ctx->notify_state;
        rc.conflict_mark = [] { return std::optional<std::string>(); };
        rc.refresh_auto_title = [] {};
        rc.own_session_id = ctx->session_id;
        rc.on_pending_task_hint = [] {};
        rc.on_inject = [post](const std::string& text, const std::optional<std::string>& source) {
            post(text, source, "inject");
        };
        rc.on_answer_question = [post](const AnswerQuestion& a) {
            post(a.text, std::string("question-answer"), "answer qid=" + str::num(a.question_id));
        };
        react_to_event(message, rc);
    };
}

}  // namespace lictor::attach
