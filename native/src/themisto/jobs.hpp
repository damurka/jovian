#ifndef THEMISTO_JOBS_HPP
#define THEMISTO_JOBS_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "cell_queue.hpp"
#include "session_hub.hpp"

namespace themisto
{
    // One execution that somebody asked for over plain HTTP: what it printed and how it ended are collected here,
    // for whoever asks, since there is no connection to send them to.
    //
    // Its output is a list as in a notebook file (nbformat): {"output_type": "stream", "name", "text"},
    // {"output_type": "execute_result" | "display_data", "data", "metadata", "execution_count"?} and
    // {"output_type": "error", "ename", "evalue", "traceback"}.
    class Job
    {
    public:
        Job(std::string id, std::string code) : m_id(std::move(id)), m_code(std::move(code)) {}

        const std::string& id() const { return m_id; }
        bool ended() const;

        // {"id", "status", "created", "started"?, "ended"?, "executionCount"?, "error"?, "userExpressions"?}: with
        // `whole`, "code" and "output" too. The status is "queued", "running", or as in an "executed" frame.
        adrastea::json toJson(bool whole) const;

        // Until it has ended, or `giveUp()`, which is asked several times a second: whether it has.
        bool wait(const std::function<bool()>& giveUp) const;

        // From now on, outputs are handed on as they come too, once each, as the kernel sent them.
        void follow();
        // The next of them; none when it has ended and there are no more, or after a tenth of a second.
        std::optional<adrastea::json> next();

        // From the hub, under its lock.
        void see(const RelayedMessage& message);
        void end(const adrastea::json& executedFrame);

        std::size_t bytes() const;

        // Of output in each: the oldest is dropped beyond it.
        static constexpr std::size_t kMaxBytes = 16u << 20;

    private:
        struct Output
        {
            adrastea::json value;
            std::size_t bytes = 0;
            std::string displayId;
        };
        void add(Output output);
        void update(const Output& output);
        void trim();
        void announce(const Output& output);
        static std::int64_t now();

        const std::string m_id;
        const std::string m_code;
        const std::int64_t m_created = now();

        mutable std::mutex m_mutex;
        mutable std::condition_variable m_changed;
        std::int64_t m_started = 0;
        std::int64_t m_finished = 0;
        std::deque<Output> m_output;
        std::size_t m_bytes = 0;
        bool m_truncated = false;
        bool m_clearOnNext = false;
        std::optional<adrastea::json> m_end;
        bool m_followed = false;
        std::deque<Output> m_news;
        std::size_t m_newsBytes = 0;
    };

    // The jobs of a session. They run in the session's queue, in turn with everything else, whether or not anybody
    // waits, and the last finished ones are kept.
    class Jobs
    {
    public:
        Jobs(std::shared_ptr<SessionHub> hub, std::shared_ptr<CellQueue> queue) : m_hub(std::move(hub)), m_queue(std::move(queue)) {}
        ~Jobs();

        // `options` as in an "execute" frame. Throws CallError when it can't be run: the queue is full (429), the kernel
        // has ended or the id is taken (409).
        std::shared_ptr<Job> submit(std::string id, const std::string& code, adrastea::json options);
        std::shared_ptr<Job> find(const std::string& id) const;
        // Without code and output, the oldest first.
        adrastea::json list() const;
        // One that waits never runs; one that runs is interrupted. False when there is nothing (left) to cancel.
        bool cancel(const std::string& id);
        void forget(const std::string& id);

        // Finished ones: that many, and with that much output.
        static constexpr std::size_t kMaxKept = 200;
        static constexpr std::size_t kMaxKeptBytes = 64u << 20;

    private:
        void prune();

        const std::shared_ptr<SessionHub> m_hub;
        const std::shared_ptr<CellQueue> m_queue;
        mutable std::mutex m_mutex;
        std::deque<std::shared_ptr<Job>> m_jobs;
    };
}

#endif
