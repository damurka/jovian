#include "kernel_calls.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

#include "adrastea/guid.hpp"

#include "r_code.hpp"

namespace themisto
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using namespace std::chrono_literals;

        // What came for one request, handed from the hub's thread to the one waiting.
        struct Inbox
        {
            struct Item
            {
                std::string type;
                json content;
                std::string ended; // the kernel did, and why
            };
            std::mutex mutex;
            std::condition_variable arrived;
            std::deque<Item> items;

            void put(Item item)
            {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    items.push_back(std::move(item));
                }
                arrived.notify_all();
            }
            std::optional<Item> take(std::chrono::milliseconds atMost)
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (!arrived.wait_for(lock, atMost, [this] { return !items.empty(); })) return std::nullopt;
                Item item = std::move(items.front());
                items.pop_front();
                return item;
            }
        };

        // `send(msgId)` sends the request, or says why not. `output`: wait for what it prints, not only for the reply.
        json call(SessionRegistry& registry, const std::string& sessionId, const KernelWait& wait, bool output,
                  const std::function<std::string(const std::string&)>& send)
        {
            auto session = registry.getSession(sessionId);
            if (!session) throw CallError(404, "session not found");
            if (session->status == SessionStatus::Crashed) throw CallError(409, "The session's kernel has ended; a restart starts a new one");

            const std::string msgId = wait.id.empty() ? adrastea::newGuid().toString() : wait.id;
            auto inbox = std::make_shared<Inbox>();
            const auto hub = session->hub;
            if (wait.unlimited) session->cells->setUnlimited(msgId);
            session.reset(); // not kept from ending
            Listener listener;
            listener.onMessage = [inbox](const RelayedMessage& message) {
                const std::string type = message.type();
                if (type == "stream" || type == "status" || type.ends_with("_reply")) inbox->put({ type, message.content(), "" });
            };
            listener.onEvent = [inbox](SessionEvent event, const std::string& detail) {
                if (event == SessionEvent::KernelRestarted) return;
                inbox->put({ "", {}, event == SessionEvent::KernelRestarting ? "The kernel was restarted" : detail.empty() ? "The kernel ended" : detail });
            };
            hub->listen(msgId, std::move(listener));
            struct Unlisten
            {
                SessionHub& hub;
                const std::string& msgId;
                ~Unlisten() { hub.unlisten(msgId); }
            } unlisten{ *hub, msgId };

            if (const std::string problem = send(msgId); !problem.empty()) throw CallError(404, problem);

            std::optional<Clock::time_point> deadline;
            auto startCounting = [&] { if (wait.timeout > 0ms && !deadline) deadline = Clock::now() + wait.timeout; };
            if (wait.fromSending) startCounting();
            std::optional<json> reply;
            bool idle = false;
            while (!reply || (output && !idle))
            {
                auto item = inbox->take(100ms);
                if (wait.onTick) wait.onTick();
                if (item && !item->ended.empty()) throw CallError(409, item->ended);
                if (item && item->type == "stream" && wait.onText) wait.onText(item->content.value("text", ""));
                if (item && item->type == "status")
                {
                    const std::string state = item->content.value("execution_state", "");
                    if (state == "busy") startCounting();
                    idle = idle || state == "idle";
                }
                if (item && item->type.ends_with("_reply"))
                {
                    reply = std::move(item->content);
                    if (reply->value("status", "") == "aborted") break; // and says nothing more
                }
                // The rest of the output is right behind the reply, on another channel; a kernel that never says it is
                // idle is not waited for long.
                if (item && reply) deadline = Clock::now() + 2s;

                if (registry.stopping() || (!reply && wait.cancelled && wait.cancelled())) throw CallError(503, "The request was cancelled", kCancelled);
                if (item || !deadline || Clock::now() < *deadline) continue;
                if (reply) break;
                if (!wait.fromSending) registry.sendInterrupt(sessionId, adrastea::newGuid().toString());
                throw CallError(504, "Execution timed out after " + std::to_string(wait.timeout.count()) + "ms" +
                                     (wait.fromSending ? "" : " (the kernel was interrupted)"), "Timeout");
            }
            return std::move(*reply);
        }

        std::string kernelTypeOf(SessionRegistry& registry, const std::string& sessionId)
        {
            auto session = registry.getSession(sessionId);
            if (!session) throw CallError(404, "session not found");
            return session->options.kernelType;
        }

        // A silent execution of nothing, with one user expression: no output, no execution count.
        json askKernel(SessionRegistry& registry, const std::string& sessionId, const json& expressions, const KernelWait& wait, bool onlyLooks)
        {
            const json options = { { "silent", true }, { "storeHistory", false }, { "userExpressions", expressions } };
            // The kernel aborts what waits behind a cell that failed with stop_on_error, whoever sent it: a Jupyter
            // client's cells go to it directly, not through our queue. The question has then not been asked: again, once
            // the kernel is done aborting. Not for ever: a kernel may have another reason.
            constexpr int kTries = 10;
            for (int tried = 1;; ++tried)
            {
                json reply = call(registry, sessionId, wait, false, [&](const std::string& msgId) {
                    return std::string(registry.sendExecute(sessionId, msgId, "", options, 0, {}, onlyLooks) ? "" : "session not found");
                });
                if (reply.value("status", "") != "aborted" || tried == kTries) return reply;
                std::this_thread::sleep_for(100ms);
            }
        }

        const json& answerTo(const json& reply, const std::string& key)
        {
            static const json none = json::object();
            const json::json_pointer path("/user_expressions/" + key);
            return reply.contains(path) ? reply.at(path) : none;
        }

        std::string plainText(const json& answer)
        {
            const json::json_pointer text("/data/text~1plain");
            return answer.contains(text) && answer.at(text).is_string() ? answer.at(text).get<std::string>() : "null";
        }

        // The answer under `key` in a reply, as the text it gives. `what` names it in an error.
        std::string textOf(const json& reply, const std::string& key, const std::string& what)
        {
            const json& answer = answerTo(reply, key);
            if (answer.value("status", "") != "ok")
            {
                std::string why = "no reply";
                for (const char* field : { "ename", "evalue" })
                {
                    if (answer.contains(field) && answer[field].is_string() && !answer[field].get_ref<const std::string&>().empty()) why = answer[field].get<std::string>();
                }
                throw CallError(422, what + " failed: " + why);
            }
            return plainText(answer);
        }

        std::string evaluate(SessionRegistry& registry, const std::string& sessionId, const std::string& key, const std::string& expression,
                             const std::string& what, const KernelWait& wait, bool onlyLooks = false)
        {
            return textOf(askKernel(registry, sessionId, { { key, expression } }, wait, onlyLooks), key, what);
        }

        // (a JSON string is a valid R string)
        std::string heraCall(const std::string& method, const json& args)
        {
            return "base::as.environment(\"tools:jovian\")$.jv.rpc.call(" + json(method).dump() + ", " + json(args.dump()).dump() + ")";
        }

        // Asked together with a list of variables: whether nothing can change them but what the kernel is sent. R runs
        // `later`'s callbacks (and so promises, a server in the session) and tcltk's while it is idle.
        constexpr const char* kStillKey = ".jovian_still";
        constexpr const char* kRStill = "!base::any(base::c('later', 'tcltk') %in% base::loadedNamespaces())";
    }

    json executeAndWait(SessionRegistry& registry, const std::string& sessionId, const std::string& code, const json& options, const KernelWait& wait)
    {
        return call(registry, sessionId, wait, true, [&](const std::string& msgId) {
            return std::string(registry.sendExecute(sessionId, msgId, code, options) ? "" : "session not found");
        });
    }

    json requestAndWait(SessionRegistry& registry, const std::string& sessionId, const std::string& type, const json& content, const KernelWait& wait)
    {
        return call(registry, sessionId, wait, false, [&](const std::string& msgId) {
            std::string error;
            registry.sendRequest(sessionId, "shell", type, msgId, content, error);
            return error;
        });
    }

    std::string callR(SessionRegistry& registry, const std::string& sessionId, const std::string& method, const json& args, const KernelWait& wait)
    {
        if (kernelTypeOf(registry, sessionId) != "r") throw CallError(409, method + ": only for R sessions (Elara)");
        return evaluate(registry, sessionId, ".jovian_rpc", heraCall(method, args), method, wait);
    }

    std::string listVariables(SessionRegistry& registry, const std::string& sessionId, const KernelWait& wait)
    {
        auto session = registry.getSession(sessionId);
        if (!session) throw CallError(404, "session not found");
        const std::string type = session->options.kernelType;
        const auto variables = session->variables;
        if (auto list = variables->list(); list && session->status == SessionStatus::Ready) return *list;
        session.reset();
        const std::uint64_t mark = variables->mark();

        std::string key = ".jovian_rpc", what = "var_list";
        json expressions = { { key, heraCall(what, json::object()) }, { kStillKey, kRStill } };
        if (type == "python")
        {
            key = ".jovian_variables", what = "jovian_variables";
            expressions = { { key, "" }, { kStillKey, "" } }; // (Carpo answers both itself)
        }
        else if (type == "stata")
        {
            key = ".callisto_dataset", what = "callisto_dataset";
            expressions = { { key, "" } };
        }
        else if (type != "r") throw CallError(409, "var_list: only for R sessions (Elara)");
        const json reply = askKernel(registry, sessionId, expressions, wait, true);
        const std::string list = textOf(reply, key, what);
        if (type == "stata" || plainText(answerTo(reply, kStillKey)).find("TRUE") != std::string::npos) variables->remember(mark, list);
        return list;
    }

    std::string readTable(SessionRegistry& registry, const std::string& sessionId, const json& request, const KernelWait& wait)
    {
        const std::string type = kernelTypeOf(registry, sessionId);
        if (type == "python") return evaluate(registry, sessionId, ".jovian_table", request.dump(), "jovian_table", wait);
        if (type == "stata") return evaluate(registry, sessionId, ".callisto_data", request.dump(), "callisto_data", wait, true);
        return callR(registry, sessionId, "var_table", request, wait); // (reading a table may run code: a lazy one's)
    }

    json loadedPackages(SessionRegistry& registry, const std::string& sessionId, const std::function<bool()>& cancelled)
    {
        auto session = registry.getSession(sessionId);
        if (!session || session->options.kernelType != "r" || session->status != SessionStatus::Ready || session->cells->any() ||
            session->hub->executionState() == "busy") return nullptr;
        session.reset();
        try
        {
            KernelWait wait;
            wait.timeout = 10s;
            wait.fromSending = true;
            wait.cancelled = cancelled;
            const auto state = stateFromReply(askKernel(registry, sessionId, { { kRStateKey, kRStateExpression } }, wait, true));
            return state && state->loaded ? json(*state->loaded) : json(nullptr);
        }
        catch (const CallError&)
        {
            return nullptr;
        }
    }
}
