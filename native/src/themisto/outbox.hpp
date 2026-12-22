#ifndef THEMISTO_OUTBOX_HPP
#define THEMISTO_OUTBOX_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "session_hub.hpp"

namespace themisto
{
    // Everything the supervisor sends to one WebSocket client, sent by a
    // thread of its own.
    //
    // Why: ixwebsocket sends through the connection's own thread, which
    // flushes its send buffer until it is empty and reads nothing meanwhile.
    // When the relay handed every kernel message straight to ws->send(), a
    // kernel producing messages faster than the client drained them (tens of
    // thousands a second) kept that buffer from ever emptying: the
    // connection stopped reading the client's requests for good, and the
    // session no longer answered. So:
    //   - producers (the session's poll thread, the request handlers) only
    //     push() -- no network I/O, and no lock held across one;
    //   - the sender thread takes everything queued at once and sends it as
    //     few frames as possible: frames joined with '\n' (the JSON the relay
    //     sends never contains a raw newline), up to kFrameBytes each (only
    //     Themisto's own protocol: Jupyter's has one message per frame);
    //   - and before sending more it waits while the transport still holds more
    //     than kMaxBuffered unsent bytes, so the connection thread finishes
    //     flushing and gets back to reading.
    //
    // A client that stops reading does not take the supervisor's memory with
    // it: with more than `maxQueued` bytes waiting it is disconnected (the
    // other clients of the session are not affected).
    class Outbox : public std::enable_shared_from_this<Outbox>
    {
    public:
        // How a connection is written to. All called on the sender thread only.
        struct Transport
        {
            std::function<void(const std::string& data, bool binary)> send;
            // How much is still unsent (ixwebsocket's bufferedAmount); 0 when send() returns only once it is sent.
            std::function<std::size_t()> buffered;
            std::function<void(int code, const std::string& reason)> close;
        };

        static constexpr std::size_t kFrameBytes = 1 << 20;
        static constexpr std::size_t kMaxBuffered = 1 << 20;
        static constexpr std::size_t kDefaultMaxQueued = 512u << 20;
        // WebSocket close code 1013, "try again later".
        static constexpr int kTooSlow = 1013;

        static std::shared_ptr<Outbox> start(Transport transport, bool joinFrames, std::size_t maxQueued = kDefaultMaxQueued)
        {
            auto outbox = std::shared_ptr<Outbox>(new Outbox(std::move(transport), joinFrames, maxQueued));
            // The thread keeps the outbox alive until it has finished, so
            // closing never has to wait for it (it may run on the very thread
            // ixwebsocket needs to finish a send).
            std::thread([self = outbox]() { self->run(); }).detach();
            return outbox;
        }

        void push(Frame frame)
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_stopping) return;
                // one message is always taken, however large: only what piles up behind it is a slow client
                if (m_maxQueued != 0 && m_queuedBytes > 0 && m_queuedBytes + frame.size() > m_maxQueued)
                {
                    m_queue.clear();
                    m_abandoned = true;
                    finishLocked(kTooSlow, "too far behind the kernel's output");
                }
                else
                {
                    m_queuedBytes += frame.size();
                    m_queue.push_back(std::move(frame));
                }
            }
            m_cv.notify_one();
        }

        // Sends what is queued, then closes the connection.
        void finish(int code, std::string reason)
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_stopping) return;
                finishLocked(code, std::move(reason));
            }
            m_cv.notify_all();
        }

        // Stops at once, dropping what is queued (the connection is gone).
        void abandon()
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_stopping = true;
                m_abandoned = true;
                m_closeCode = 0;
                m_queue.clear();
            }
            m_cv.notify_all();
        }

    private:
        Outbox(Transport transport, bool joinFrames, std::size_t maxQueued)
            : m_transport(std::move(transport)), m_joinFrames(joinFrames), m_maxQueued(maxQueued) {}

        void finishLocked(int code, std::string reason)
        {
            m_stopping = true;
            m_closeCode = code;
            m_closeReason = std::move(reason);
        }

        bool abandoned()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_abandoned;
        }

        void send(const std::string& data, bool binary)
        {
            m_transport.send(data, binary);
            while (m_transport.buffered() > kMaxBuffered && !abandoned())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }

        void sent(std::size_t bytes)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_queuedBytes -= bytes;
        }

        void run()
        {
            for (;;)
            {
                std::deque<Frame> batch;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_cv.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
                    if (m_queue.empty()) break; // stopping, nothing left
                    batch.swap(m_queue);
                }

                while (!batch.empty() && !abandoned())
                {
                    Frame first = std::move(batch.front());
                    batch.pop_front();
                    std::size_t bytes = first.size();
                    const bool joins = m_joinFrames && !first.binary && !batch.empty() && !batch.front().binary &&
                                       bytes + batch.front().size() + 1 <= kFrameBytes;
                    if (!joins)
                    {
                        // a message on its own (every large one) is sent as it is, not copied
                        send(*first.data, first.binary);
                        sent(bytes);
                        continue;
                    }
                    std::string joined = *first.data;
                    while (!batch.empty() && !batch.front().binary && joined.size() + batch.front().size() + 1 <= kFrameBytes)
                    {
                        joined += '\n';
                        joined += *batch.front().data;
                        bytes += batch.front().size();
                        batch.pop_front();
                    }
                    send(joined, false);
                    sent(bytes);
                }
            }

            int code = 0;
            std::string reason;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                code = m_closeCode;
                reason = m_closeReason;
            }
            if (code != 0) m_transport.close(code, reason);
        }

        Transport m_transport;
        const bool m_joinFrames;
        const std::size_t m_maxQueued;
        std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<Frame> m_queue;
        // Queued and not yet handed to the transport, the batch being sent included.
        std::size_t m_queuedBytes = 0;
        bool m_stopping = false;
        bool m_abandoned = false;
        int m_closeCode = 0;
        std::string m_closeReason;
    };
}

#endif
