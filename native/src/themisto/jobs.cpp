#include "jobs.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "kernel_calls.hpp"

namespace themisto
{
    using adrastea::json;
    using namespace std::chrono_literals;

    namespace
    {
        std::string textAt(const json& object, const char* field)
        {
            return object.is_object() && object.contains(field) && object[field].is_string() ? object[field].get<std::string>() : "";
        }

        std::size_t sizeOf(const json& value)
        {
            return value.dump(-1, ' ', false, json::error_handler_t::replace).size();
        }

        bool isStream(const json& output)
        {
            return output["output_type"] == "stream";
        }
    }

    // ---- Job ----

    std::int64_t Job::now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    bool Job::ended() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_end.has_value();
    }

    std::size_t Job::bytes() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_bytes + m_code.size();
    }

    json Job::toJson(bool whole) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        json about = { { "id", m_id }, { "status", m_started ? "running" : "queued" }, { "created", m_created } };
        if (m_started) about["started"] = m_started;
        if (m_end)
        {
            about["ended"] = m_finished;
            for (const auto& [name, value] : m_end->items())
            {
                if (name != "type" && name != "id") about[name] = value;
            }
        }
        if (m_truncated) about["truncated"] = true;
        if (whole)
        {
            about["code"] = m_code;
            about["output"] = json::array();
            for (const Output& output : m_output) about["output"].push_back(output.value);
        }
        return about;
    }

    bool Job::wait(const std::function<bool()>& giveUp) const
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_end)
        {
            m_changed.wait_for(lock, 100ms);
            if (m_end) break;
            lock.unlock();
            const bool left = giveUp && giveUp();
            lock.lock();
            if (left) return m_end.has_value();
        }
        return true;
    }

    void Job::follow()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_followed = true;
        for (const Output& output : m_output) announce(output);
    }

    void Job::announce(const Output& output)
    {
        if (!m_followed) return;
        // A reader this far behind is not given the rest: it would all be kept here.
        if (m_newsBytes + output.bytes > 4 * kMaxBytes)
        {
            m_truncated = true;
            return;
        }
        m_newsBytes += output.bytes;
        m_news.push_back(output);
    }

    std::optional<json> Job::next()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_news.empty() && !m_end) m_changed.wait_for(lock, 100ms);
        if (m_news.empty()) return std::nullopt;
        Output output = std::move(m_news.front());
        m_news.pop_front();
        m_newsBytes -= output.bytes;
        return std::move(output.value);
    }

    void Job::trim()
    {
        while (m_bytes > kMaxBytes)
        {
            m_truncated = true;
            Output& oldest = m_output.front();
            std::size_t cut = m_bytes - kMaxBytes;
            if (isStream(oldest.value) && cut < oldest.bytes)
            {
                std::string& text = oldest.value["text"].get_ref<std::string&>();
                while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) ++cut; // not inside a character
                text.erase(0, cut);
                oldest.bytes -= cut;
                m_bytes -= cut;
                return;
            }
            m_bytes -= oldest.bytes;
            m_output.pop_front();
        }
    }

    void Job::add(Output output)
    {
        if (std::exchange(m_clearOnNext, false))
        {
            m_output.clear();
            m_bytes = 0;
        }
        announce(output);
        m_bytes += output.bytes;
        Output* last = m_output.empty() ? nullptr : &m_output.back();
        if (last && isStream(output.value) && isStream(last->value) && last->value["name"] == output.value["name"])
        {
            last->value["text"].get_ref<std::string&>() += output.value["text"].get_ref<const std::string&>();
            last->bytes += output.bytes;
        }
        else m_output.push_back(std::move(output));
        trim();
    }

    // An output shown before says something else now.
    void Job::update(const Output& output)
    {
        announce(output);
        for (Output& shown : m_output)
        {
            if (output.displayId.empty() || shown.displayId != output.displayId) continue;
            shown.value["data"] = output.value["data"];
            shown.value["metadata"] = output.value["metadata"];
            m_bytes = m_bytes - shown.bytes + output.bytes;
            shown.bytes = output.bytes;
        }
        trim();
    }

    void Job::see(const RelayedMessage& message)
    {
        const std::string type = message.type();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_end) return;
            if (type == "status")
            {
                if (m_started != 0 || textAt(message.content(), "execution_state") != "busy") return;
                m_started = now();
            }
            else if (type == "stream")
            {
                const json& content = message.content();
                const std::string text = textAt(content, "text");
                add({ { { "output_type", "stream" }, { "name", textAt(content, "name") }, { "text", text } }, text.size(), "" });
            }
            else if (type == "execute_result" || type == "display_data" || type == "update_display_data")
            {
                const json& content = message.content();
                const bool result = type == "execute_result";
                json value = { { "output_type", result ? "execute_result" : "display_data" },
                               { "data", content.value("data", json::object()) }, { "metadata", content.value("metadata", json::object()) } };
                if (result && content.contains("execution_count")) value["execution_count"] = content["execution_count"];
                const std::size_t bytes = sizeOf(value);
                Output output{ std::move(value), bytes, content.contains("transient") ? textAt(content["transient"], "display_id") : "" };
                if (type == "update_display_data") update(output);
                else add(std::move(output));
            }
            else if (type == "error")
            {
                const json& content = message.content();
                json value = { { "output_type", "error" }, { "ename", textAt(content, "ename") }, { "evalue", textAt(content, "evalue") },
                               { "traceback", content.value("traceback", json::array()) } };
                const std::size_t bytes = sizeOf(value);
                add({ std::move(value), bytes, "" });
            }
            else if (type == "clear_output")
            {
                m_clearOnNext = message.content().value("wait", false);
                if (!m_clearOnNext)
                {
                    m_output.clear();
                    m_bytes = 0;
                }
            }
            else return;
        }
        m_changed.notify_all();
    }

    void Job::end(const json& executedFrame)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_end) return;
            m_end = executedFrame;
            m_finished = now();
        }
        m_changed.notify_all();
    }

    // ---- Jobs ----

    Jobs::~Jobs()
    {
        for (const auto& job : m_jobs) m_hub->unlisten(job->id());
    }

    std::shared_ptr<Job> Jobs::submit(std::string id, const std::string& code, json options)
    {
        if (!options.is_object()) throw CallError(400, "options is not an object");
        // Nobody could answer a question: the kernel says so to the code that asks one.
        options["allowStdin"] = false;
        CellQueue::Cell cell;
        try
        {
            cell = CellQueue::Cell::read(std::move(id), code, std::move(options), 0);
        }
        catch (const std::exception& e)
        {
            throw CallError(400, std::string("invalid options: ") + e.what());
        }
        auto job = std::make_shared<Job>(cell.id, code);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (std::any_of(m_jobs.begin(), m_jobs.end(), [&](const auto& other) { return other->id() == job->id(); }))
            {
                throw CallError(409, "there is a job " + job->id() + " already");
            }
            m_jobs.push_back(job);
        }

        Listener listener;
        listener.onMessage = [job](const RelayedMessage& message) { job->see(message); };
        listener.onEvent = [job](SessionEvent event, const std::string& detail) {
            if (event == SessionEvent::KernelRestarted) return;
            job->end({ { "status", "failed" }, { "error", event == SessionEvent::KernelRestarting ? "The kernel was restarted"
                                                                       : detail.empty() ? "The kernel ended" : detail } });
        };
        listener.onTold = [job](const json& frame) { job->end(frame); };
        m_hub->listen(job->id(), std::move(listener));

        if (const std::string problem = m_queue->add(std::move(cell)); !problem.empty())
        {
            forget(job->id());
            throw CallError(m_queue->full() ? 429 : 409, problem);
        }
        prune();
        return job;
    }

    std::shared_ptr<Job> Jobs::find(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = std::find_if(m_jobs.begin(), m_jobs.end(), [&](const auto& job) { return job->id() == id; });
        return found == m_jobs.end() ? nullptr : *found;
    }

    json Jobs::list() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        json all = json::array();
        for (const auto& job : m_jobs) all.push_back(job->toJson(false));
        return all;
    }

    bool Jobs::cancel(const std::string& id)
    {
        const auto job = find(id);
        return job && !job->ended() && m_queue->cancel(id);
    }

    void Jobs::forget(const std::string& id)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::erase_if(m_jobs, [&](const auto& job) { return job->id() == id; });
        }
        m_hub->unlisten(id);
    }

    void Jobs::prune()
    {
        std::vector<std::string> gone;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::size_t kept = 0, bytes = 0;
            for (auto job = m_jobs.rbegin(); job != m_jobs.rend(); ++job)
            {
                if (!(*job)->ended()) continue;
                bytes += (*job)->bytes();
                if (++kept > kMaxKept || bytes > kMaxKeptBytes) gone.push_back((*job)->id());
            }
        }
        for (const std::string& id : gone) forget(id);
    }
}
