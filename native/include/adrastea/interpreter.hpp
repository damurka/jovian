#ifndef ADRASTEA_INTERPRETER_HPP
#define ADRASTEA_INTERPRETER_HPP

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "comm.hpp"
#include "adrastea.hpp"
#include "control_messenger.hpp"
#include "history_manager.hpp"
#include "request_context.hpp"

namespace adrastea
{
    class Interpreter;

    ADRASTEA_API bool registerInterpreter(Interpreter* interpreter);
    ADRASTEA_API Interpreter& getInterpreter();

    // Whether this process is a forked child of the kernel (mclapply(), multiprocessing): it runs the user's code,
    // but is not the kernel.
    ADRASTEA_API bool isForkedChild() noexcept;

    // Ends this process if it is one: a child that comes back from the cell it was forked in (os.fork() without
    // os._exit()) must not go on to answer for the kernel, nor take its connections down.
    ADRASTEA_API void endIfForked();

    struct ADRASTEA_API ExecuteRequestConfig
    {
        bool silent;
        bool store_history;
        bool allow_stdin;
    };

    class ADRASTEA_API Interpreter
    {
    public:

        Interpreter();
        virtual ~Interpreter();

        Interpreter(const Interpreter&) = delete;
        Interpreter& operator=(const Interpreter&) = delete;

        Interpreter(Interpreter&&) = delete;
        Interpreter& operator=(Interpreter&&) = delete;

        void configure();

        using send_reply_callback = std::function<void(json)>;
        void executeRequest(RequestContext context,
            send_reply_callback callback,
            const std::string& code,
            ExecuteRequestConfig config,
            json user_expressions);

        json completeRequest(const std::string& code, int cursor_pos);

        json inspectRequest(const std::string& code, int cursor_pos, int detail_level);

        json isCompleteRequest(const std::string& code);
        json kernelInfoRequest();

        // The Jupyter debug protocol (JEP 47): a debug_request's content (a Debug Adapter Protocol request) and its
        // reply (a DAP response). An interpreter without a debugger answers every one with success: false.
        json debugRequest(const json& request);
        // A DAP event ("stopped", "continued", ...) on IOPub, as a debug_event
        void publishDebugEvent(json event, bool flushOutput = true);

        json shutdownRequest(bool restart);
        json interruptRequest();

        json internalRequest(const json& message);

        // Whether a request of this msg_type (complete_request, ...) can be
        // answered WHILE an execution is running, from another thread. An
        // interpreter that says yes promises its handler for that request is
        // safe to call concurrently with executeRequestImpl() and with any
        // other request. Default: none -- they wait for the execution.
        bool answersWhileBusy(const std::string& msg_type) const;

        // Called on the kernel thread every few milliseconds while it is
        // idle (no request waiting): where an interpreter runs its own event
        // loop so timers and callbacks progress between requests. Output it
        // produces is published as part of the last request. Default: none.
        void idle();

        // publish(msg_type, metadata, content)
        using publisher_type = std::function<void(RequestContext, const std::string&, json, json, buffer_sequence)>;
        void registerPublisher(const publisher_type& publisher);

        // stdout/stderr text is coalesced: small writes (a print() in a loop
        // is one or two writes per line) are buffered and published as one
        // stream message at most every ~50ms, or sooner once 16KB pile up.
        // Publishing each write on its own floods the whole pipeline (ZMQ,
        // relay, client) far faster than it can drain. Anything that must
        // come after the text -- the next kind of output, an input prompt,
        // the execute_reply -- flushes first (flushStreams()), so ordering
        // is unchanged; a background thread flushes stale text while the
        // interpreter is busy computing and not writing.
        void publishStream(const std::string& name, const std::string& text);
        void flushStreams();
        void displayData(json data, json metadata, json transient);
        void updateDisplayData(json data, json metadata, json transient);
        void publishExecutionInput(const std::string& code, int execution_count);
        void publishExecutionResult(int execution_count, json data, json metadata);
        void publishExecutionError(const std::string& ename,
            const std::string& evalue,
            const std::vector<std::string>& trace_back);
        void clearOutput(bool wait);

        // sendStdin(msg_type, metadata, content)
        using stdin_sender_type = std::function<void(RequestContext, const std::string&, json, json)>;
        void registerStdinSender(const stdin_sender_type& sender);
        using input_reply_handler_type = std::function<void(const std::string&)>;
        void registerInputHandler(const input_reply_handler_type& handler);

        // `ui`, when not null, goes in the request's content as `jovian_ui`: a question for the host's UI (an R
        // kernel's rstudioapi::showPrompt(), say), answered like any input_request
        void inputRequest(const std::string& prompt, bool pwd, const json& ui = json());
        void inputReply(const std::string& value);

        // Set from the current execute_request's allow_stdin at the top of
        // executeRequest() (interpreter.cpp), before dispatching into the
        // language-specific executeRequestImpl() -- read from a plain C
        // callback with no access to a per-call config (elara::ReadConsole()
        // in interpreter_r.cpp, carpoNativeInput() in interpreter_py.cpp),
        // only to the process-wide registered interpreter. Lives here
        // rather than being duplicated on each language backend since both
        // backends need exactly the same "capture it, read it later from an
        // unrelated callback" shape.
        bool allowsStdin() const noexcept { return m_allowStdin; }

        void registerCommManager(adrastea::CommManager* manager);

        // --- FIXED NAMING COLLISIONS HERE ---
        adrastea::CommManager& getCommManager() noexcept;
        const adrastea::CommManager& getCommManager() const noexcept;

        const json& parentHeader() const noexcept;

        void registerControlMessenger(ControlMessenger& messenger);

        void registerHistoryManager(const HistoryManager& history);
        const HistoryManager& getHistoryManager() const noexcept;

    protected:

        ControlMessenger& getControlMessenger();

    private:

        virtual void configureImpl() = 0;

        virtual void executeRequestImpl(send_reply_callback cb,
            int execution_counter,
            const std::string& code,
            ExecuteRequestConfig config,
            json user_expressions) = 0;

        virtual json completeRequestImpl(const std::string& code,
            int cursor_pos) = 0;

        virtual json inspectRequestImpl(const std::string& code,
            int cursor_pos,
            int detail_level) = 0;

        virtual json isCompleteRequestImpl(const std::string& code) = 0;

        virtual json kernelInfoRequestImpl() = 0;
        virtual json debugRequestImpl(const json& request);

        virtual json shutdownRequestImpl(bool restart) = 0;
        virtual json interruptRequestImpl() = 0;

        virtual json internalRequestImpl(const json& message);

        virtual bool answersWhileBusyImpl(const std::string& /*msg_type*/) const { return false; }
        virtual void idleImpl() {}

        json buildDisplayContent(json data, json metadata, json transient);

        virtual void setRequestContext(RequestContext context);
        virtual const RequestContext& getRequestContext() const noexcept;

        publisher_type m_publisher;
        stdin_sender_type m_stdin;
        int m_executionCount;
        adrastea::CommManager* p_commManager;
        input_reply_handler_type m_inputReplyHandler;
        ControlMessenger* p_messenger;
        const HistoryManager* p_history;
        RequestContext m_requestContext;
        bool m_allowStdin = false;

    private:

        void flushStreamsLocked();
        void publishStreamLocked(const std::string& name, const std::string& text);

        // What a forked child (mclapply(), multiprocessing, os.fork()) prints: a child has none of this process's
        // threads, so it can send nothing itself. It writes to a pipe, which this process reads and publishes.
        void listenToChildren();
        void readChildrenLocked();
        std::string m_childText; // read, and not yet a whole record
        std::thread m_childReader;
        void streamFlusherLoop();

        // Text waiting to go out, one entry per stream (stdout, stderr), in
        // the order the streams were first written to since the last flush
        struct PendingStream
        {
            std::string name;
            std::string text;
            RequestContext context;
        };

        std::mutex m_streamMutex;
        std::condition_variable m_streamCv;
        std::vector<PendingStream> m_streamPending;
        std::size_t m_streamPendingBytes = 0;
        std::chrono::steady_clock::time_point m_streamLastFlush{};
        std::thread m_streamFlusher;
        bool m_streamQuit = false;
    };

    // --- FIXED INLINE DEFINITIONS HERE ---
    inline adrastea::CommManager& Interpreter::getCommManager() noexcept
    {
        return *p_commManager;
    }

    inline const adrastea::CommManager& Interpreter::getCommManager() const noexcept
    {
        return *p_commManager;
    }
}

#endif
