#ifndef ADRASTEA_SIGNALS_HPP
#define ADRASTEA_SIGNALS_HPP

#ifndef _WIN32
#include <csignal>
#include <pthread.h>
#endif

namespace adrastea
{
    // Signals that come to this thread while one of these exists wait until it is gone.
    //
    // A signal makes ZeroMQ's calls fail (EINTR), which zmq.hpp throws: a child of the user's code that ended while the
    // kernel waited for its next request (SIGCHLD: parallel::mcparallel(), multiprocessing) ended the kernel with it.
    // A thread started meanwhile inherits this for good: signals are for the language's own thread.
    class SignalsLater
    {
    public:

#ifndef _WIN32
        // `interruptible`: all but those the kernels interrupt a cell with
        explicit SignalsLater(bool interruptible = false)
        {
            sigset_t held;
            sigfillset(&held);
            // (these are about what the thread itself is doing)
            for (int own : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP }) sigdelset(&held, own);
            if (interruptible)
            {
                sigdelset(&held, SIGINT);
                sigdelset(&held, SIGUSR2);
            }
            pthread_sigmask(SIG_BLOCK, &held, &m_before);
        }
        ~SignalsLater()
        {
            pthread_sigmask(SIG_SETMASK, &m_before, nullptr);
        }

    private:

        sigset_t m_before;

    public:
#else
        explicit SignalsLater(bool = false) {}
        ~SignalsLater() {}
#endif

        SignalsLater(const SignalsLater&) = delete;
        SignalsLater& operator=(const SignalsLater&) = delete;
    };
}

#endif
