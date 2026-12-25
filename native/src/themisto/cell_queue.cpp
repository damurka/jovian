#include "cell_queue.hpp"

#include <algorithm>
#include <utility>

#include "adrastea/guid.hpp"

namespace themisto
{
    using adrastea::json;
    using namespace std::chrono_literals;

    namespace
    {
        constexpr const char* kAborted = "Execution aborted: an earlier execution failed with stopOnError";
        constexpr const char* kEnded = "The session's kernel has ended; a restart starts a new one";
        constexpr const char* kStopping = "the session was stopped";
        constexpr const char* kCancelledCell = "Execution cancelled";

        json executed(const std::string& id, const std::string& status)
        {
            return { { "type", "executed" }, { "id", id }, { "status", status } };
        }

        json failed(const std::string& id, const std::string& status, const std::string& why)
        {
            json frame = executed(id, status);
            frame["error"] = why;
            return frame;
        }

        std::string textAt(const json& object, const char* field)
        {
            return object.contains(field) && object[field].is_string() ? object[field].get<std::string>() : "";
        }
    }

    CellQueue::Cell CellQueue::Cell::read(std::string id, std::string code, json options, SessionHub::SubscriberId client)
    {
        Cell cell;
        cell.timeout = std::chrono::milliseconds(std::max(0LL, options.value("timeout", 0LL)));
        cell.interruptOnTimeout = options.value("interruptOnTimeout", true);
        cell.stopOnError = options.value("stopOnError", false);
        for (const char* flag : { "silent", "storeHistory", "allowStdin" }) (void)options.value(flag, false);
        cell.id = id.empty() ? adrastea::newGuid().toString() : std::move(id);
        cell.code = std::move(code);
        cell.options = std::move(options);
        cell.client = client;
        return cell;
    }

    CellQueue::CellQueue(Outside outside, std::size_t maxSize, Timing timing)
        : m_outside(std::move(outside)), m_maxSize(maxSize), m_timing(timing)
    {
        m_worker = std::thread([this] { work(); });
    }

    CellQueue::~CellQueue()
    {
        close();
    }

    void CellQueue::close()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_closed = true;
            ++m_changes;
        }
        m_changed.notify_all();
        m_turned.notify_all();
        if (m_worker.joinable()) m_worker.join();
    }

    std::function<bool()> CellQueue::gaveUp(std::uint64_t number)
    {
        return [this, number] {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_closed || !m_running || m_running->item.number != number;
        };
    }

    std::string CellQueue::refusal() const
    {
        if (m_closed) return kStopping;
        if (m_dead) return kEnded;
        if (m_waiting.size() >= m_maxSize) return "Execution queue is full";
        return "";
    }

    std::string CellQueue::add(Cell cell)
    {
        if (m_timing.longest > 0ms && (cell.timeout <= 0ms || cell.timeout > m_timing.longest))
        {
            cell.timeout = m_timing.longest;
            cell.interruptOnTimeout = true;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (std::string why = refusal(); !why.empty()) return why;
            m_waiting.push_back({ std::move(cell), m_next++ });
        }
        pump();
        return "";
    }

    std::unique_ptr<CellQueue::Turn> CellQueue::reserve(std::string& error, bool onlyLooks)
    {
        std::unique_ptr<Turn> turn;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            error = refusal();
            if (!error.empty()) return nullptr;
            turn = std::make_unique<Turn>(*this, m_next);
            m_waiting.push_back({ std::nullopt, m_next++, onlyLooks });
        }
        pump();
        return turn;
    }

    std::string CellQueue::Turn::wait(const std::function<bool()>& cancelled)
    {
        std::unique_lock<std::mutex> lock(m_queue.m_mutex);
        for (;;)
        {
            if (m_queue.m_running && m_queue.m_running->item.number == m_number) return "";
            for (const auto& [number, why] : m_queue.m_lost)
            {
                if (number == m_number) return why;
            }
            if (m_queue.m_closed) return kStopping;
            m_queue.m_turned.wait_for(lock, 100ms);
            if (cancelled)
            {
                lock.unlock();
                const bool gone = cancelled();
                lock.lock();
                if (gone) return "The request was cancelled";
            }
        }
    }

    CellQueue::Turn::~Turn()
    {
        {
            std::lock_guard<std::mutex> lock(m_queue.m_mutex);
            std::erase_if(m_queue.m_lost, [this](const auto& lost) { return lost.first == m_number; });
            std::erase_if(m_queue.m_waiting, [this](const Item& item) { return item.number == m_number; });
            if (m_queue.m_running && m_queue.m_running->item.number == m_number) m_queue.m_running.reset();
            ++m_queue.m_changes;
        }
        m_queue.m_changed.notify_all(); // the thread sends what is next
    }

    bool CellQueue::busy() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_running.has_value() || !m_waiting.empty();
    }

    bool CellQueue::full() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_waiting.size() >= m_maxSize;
    }

    bool CellQueue::cancel(const std::string& id)
    {
        std::optional<Cell> removed;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto waiting = std::find_if(m_waiting.begin(), m_waiting.end(), [&](const Item& item) { return item.cell && item.cell->id == id; });
            if (waiting != m_waiting.end())
            {
                removed = std::move(waiting->cell);
                m_waiting.erase(waiting);
            }
            else if (m_running && m_running->item.cell && m_running->item.cell->id == id && !m_running->reply && m_running->interrupt.empty())
            {
                m_running->cancelled = true;
                // Before the kernel has begun on it, an interrupt would hit whatever it is doing: see() has it wait.
                if (m_running->timed) m_running->deadline = Clock::now();
                ++m_changes;
            }
            else return false;
        }
        if (removed) m_outside.tell(removed->client, failed(id, "cancelled", kCancelledCell));
        else m_changed.notify_all();
        return true;
    }

    void CellQueue::pump()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_closed && !m_running && !m_waiting.empty())
        {
            m_running.emplace();
            m_running->item = std::move(m_waiting.front());
            m_waiting.pop_front();
            if (!m_running->item.cell)
            {
                m_turned.notify_all();
                return;
            }
            const Cell cell = *m_running->item.cell;
            const std::uint64_t number = m_running->item.number;
            lock.unlock();
            std::string problem;
            try
            {
                problem = m_outside.send(cell, gaveUp(number));
            }
            catch (const std::exception& e)
            {
                problem = e.what();
            }
            if (problem.empty()) return;
            m_outside.tell(cell.client, failed(cell.id, "failed", problem));
            lock.lock();
            if (m_running && m_running->item.number == number) m_running.reset();
        }
    }

    void CellQueue::see(const RelayedMessage& message)
    {
        const std::string parent = message.parentId();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_running || !m_running->item.cell) return;
            Running& running = *m_running;
            const auto before = running.deadline;
            if (!running.interrupt.empty())
            {
                if (parent != running.interrupt || message.type() != "interrupt_reply") return;
                running.finished = true;
            }
            else
            {
                if (parent != running.item.cell->id) return;
                const std::string type = message.type();
                if (type == "input_request")
                {
                    // Waiting for a person now, who may take as long as they like.
                    running.timed = true;
                    running.deadline.reset();
                }
                else if (type == "status")
                {
                    const std::string state = textAt(message.content(), "execution_state");
                    if (state == "idle") running.idle = true;
                    if (state == "busy" && !running.timed)
                    {
                        running.timed = true;
                        if (running.cancelled) running.deadline = Clock::now();
                        else if (running.item.cell->timeout > 0ms) running.deadline = Clock::now() + running.item.cell->timeout;
                    }
                }
                else if (type == "error") running.error = textAt(message.content(), "evalue");
                else if (type == "execute_reply") running.reply = message.content();

                if (running.reply)
                {
                    // One that was aborted never ran, and nothing more comes of it.
                    running.finished = running.idle || textAt(*running.reply, "status") == "aborted";
                    running.deadline = Clock::now() + m_timing.idleWait;
                }
            }
            // (a flood of output changes nothing the thread has to look at: only a deadline that is nearer does)
            if (!running.finished && !(running.deadline && (!before || *running.deadline < *before))) return;
            ++m_changes;
        }
        m_changed.notify_all();
    }

    void CellQueue::onEvent(SessionEvent event)
    {
        if (event == SessionEvent::KernelRestarted) return;
        {
            // The clients are told of the event itself, and know that nothing comes of what they were waiting for.
            std::lock_guard<std::mutex> lock(m_mutex);
            const bool restarting = event == SessionEvent::KernelRestarting;
            for (const Item& item : m_waiting)
            {
                if (!item.cell) m_lost.emplace_back(item.number, restarting ? "The kernel was restarted" : kEnded);
            }
            m_waiting.clear();
            // (a turn is given back by whoever has it, who is told too)
            if (m_running && m_running->item.cell) m_running.reset();
            m_dead = !restarting;
            if (event == SessionEvent::Stopped) m_closed = true;
            ++m_changes;
        }
        m_changed.notify_all();
        m_turned.notify_all();
    }

    bool CellQueue::settle(std::unique_lock<std::mutex>& lock)
    {
        if (!m_running) return !m_waiting.empty();
        Running& running = *m_running;
        const bool late = running.deadline && Clock::now() >= *running.deadline;
        if (!running.finished && !late) return false;

        if (!running.interrupt.empty())
        {
            m_running.reset();
            return true;
        }
        const Cell cell = *running.item.cell;
        if (!running.reply)
        {
            const bool cancelled = running.cancelled;
            const bool interrupting = cell.interruptOnTimeout || cancelled;
            const std::uint64_t number = running.item.number;
            const std::string why = cancelled ? std::string(kCancelledCell)
                : "Execution timed out after " + std::to_string(cell.timeout.count()) + "ms" + (interrupting ? " (the kernel was interrupted)" : "");
            std::string interrupt;
            if (interrupting)
            {
                // The next cell goes only once this is answered: sent at once, it could be what the interrupt lands
                // on, the cell that timed out having ended by itself in between.
                interrupt = running.interrupt = adrastea::newGuid().toString();
                running.deadline = Clock::now() + m_timing.interruptWait;
            }
            else m_running.reset();
            lock.unlock();
            m_outside.tell(cell.client, failed(cell.id, cancelled ? "cancelled" : "timeout", why));
            if (interrupting) m_outside.interrupt(interrupt, gaveUp(number));
            lock.lock();
            return true;
        }

        const json& reply = *running.reply;
        std::string status = textAt(reply, "status");
        if (running.error && status != "aborted") status = "error";
        json frame = executed(cell.id, status.empty() ? "error" : status);
        if (reply.contains("execution_count")) frame["executionCount"] = reply["execution_count"];
        if (reply.contains("user_expressions") && reply["user_expressions"].is_object() && !reply["user_expressions"].empty())
        {
            frame["userExpressions"] = reply["user_expressions"];
        }
        if (status == "aborted") frame["error"] = kAborted;
        else if (status != "ok")
        {
            std::string why = running.error.value_or("");
            if (why.empty()) why = textAt(reply, "evalue");
            if (why.empty()) why = textAt(reply, "ename");
            frame["error"] = why.empty() ? "Execution error" : why;
        }

        // As the kernel does with what it was sent already, stopOnError takes everything behind it along, unrun;
        // but not a question that only looks.
        std::deque<Item> aborted;
        if (status != "ok" && cell.stopOnError)
        {
            std::deque<Item> kept;
            for (Item& item : m_waiting) (item.onlyLooks ? kept : aborted).push_back(std::move(item));
            m_waiting.swap(kept);
            for (const Item& item : aborted)
            {
                if (!item.cell) m_lost.emplace_back(item.number, kAborted);
            }
        }
        m_running.reset();
        lock.unlock();
        m_outside.tell(cell.client, frame);
        for (const Item& item : aborted)
        {
            if (item.cell) m_outside.tell(item.cell->client, failed(item.cell->id, "aborted", kAborted));
        }
        m_turned.notify_all();
        lock.lock();
        return true;
    }

    void CellQueue::work()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_closed)
        {
            const std::uint64_t seen = m_changes;
            if (settle(lock))
            {
                lock.unlock();
                pump();
                lock.lock();
                continue;
            }
            const auto changed = [&] { return m_closed || m_changes != seen; };
            if (m_running && m_running->deadline)
            {
                const auto until = *m_running->deadline;
                m_changed.wait_until(lock, until, changed);
            }
            else m_changed.wait(lock, changed);
        }
    }

    // ---- ExecutionHistory ----

    void ExecutionHistory::see(const RelayedMessage& message)
    {
        const std::string type = message.type();
        // (a question long answered by the time anyone reads this)
        if (type == "input_request") return;
        const std::string parent = message.parentId();
        if (parent.empty()) return;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (type == "execute_input")
        {
            const json& content = message.content();
            json about = {
                { "id", parent },
                { "code", textAt(content, "code") },
                { "time", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() }
            };
            if (content.contains("execution_count")) about["executionCount"] = content["execution_count"];
            Entry entry;
            entry.id = parent;
            entry.about = std::move(about);
            m_entries.push_back(std::move(entry));
            if (m_entries.size() > kMaxEntries) m_entries.pop_front();
            saveLocked(); // that it was run, should this process not live to see its end; and what came late of others
            return;
        }
        // the newest first: it is nearly always that one
        const auto found = std::find_if(m_entries.rbegin(), m_entries.rend(), [&](const Entry& entry) { return entry.id == parent; });
        if (found == m_entries.rend()) return;
        Entry& entry = *found;
        // (counted as sent: a large message's content is not parsed for this)
        const Frame& frame = message.native();
        const std::size_t bytes = type == "stream" ? frame.size() : 0;
        entry.messages.push_back({ frame, bytes });
        entry.streamBytes += bytes;
        while (entry.streamBytes > kMaxStreamBytes)
        {
            const auto oldest = std::find_if(entry.messages.begin(), entry.messages.end(), [](const Item& item) { return item.streamBytes > 0; });
            if (oldest == entry.messages.end() || std::next(oldest) == entry.messages.end()) break; // at least the last
            entry.streamBytes -= oldest->streamBytes;
            entry.messages.erase(oldest);
            entry.about["truncated"] = true;
        }
        entry.unsaved = true;
        const bool over = entry.replied && entry.idle;
        entry.replied = entry.replied || type == "execute_reply";
        entry.idle = entry.idle || (type == "status" && textAt(message.content(), "execution_state") == "idle");
        if (!over && entry.replied && entry.idle) saveLocked();
    }

    std::string ExecutionHistory::toJson(const Entry& entry)
    {
        std::string text = entry.about.dump(-1, ' ', false, json::error_handler_t::replace);
        text.back() = ','; // in place of the closing brace
        text += "\"messages\":[";
        for (std::size_t i = 0; i < entry.messages.size(); ++i)
        {
            if (i > 0) text += ',';
            text += *entry.messages[i].frame.data;
        }
        return text + "]}";
    }

    std::string ExecutionHistory::toJson() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string text = "[";
        for (const Entry& entry : m_entries)
        {
            if (text.size() > 1) text += ',';
            text += toJson(entry);
        }
        return text + "]";
    }

    void ExecutionHistory::keepIn(std::shared_ptr<HistoryStore> store, const std::string& sessionId, const json& about)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_store = std::move(store);
        m_sessionId = sessionId;
        m_firstLine = json{ { "session", about } }.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
    }

    void ExecutionHistory::save()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        saveLocked();
    }

    void ExecutionHistory::saveLocked()
    {
        if (!m_store) return;
        // Written lines are only ever added, until they are many more than what they say: then all of it, anew.
        const bool anew = !m_begun || m_linesWritten > 4 * kMaxEntries || m_bytesWritten > kMaxStoredBytes;
        if (anew) m_linesWritten = m_bytesWritten = 0;
        std::string lines = anew ? m_firstLine : "";
        for (Entry& entry : m_entries)
        {
            if (!entry.unsaved && !anew) continue;
            lines += HistoryStore::line(entry.id, toJson(entry));
            entry.unsaved = false;
            ++m_linesWritten;
        }
        if (lines.empty() || (!m_begun && m_entries.empty())) return;
        m_begun = true;
        m_bytesWritten += lines.size();
        if (anew) m_store->replace(m_sessionId, std::move(lines));
        else m_store->append(m_sessionId, std::move(lines));
    }
}
