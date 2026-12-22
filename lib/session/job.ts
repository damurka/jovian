import type { JobInfo, JobResult } from '../types/index.js';
import { supervisorAnswer, type SupervisorAddress } from './supervisor-http.js';

/** How long one question to the supervisor waits for a job; wait() asks again. */
const WAIT_MS = 60_000;

/**
 * Code the supervisor runs with nobody waiting for it (Session.submit()). It is the supervisor's: it goes on when this
 * process ends, and `new Job(session.info, id)`, or Session.job(id), is the same one again.
 */
export class Job {
    readonly id: string;
    private readonly address: SupervisorAddress;
    private readonly path: string;

    constructor(session: SupervisorAddress & { sessionId: string }, id: string) {
        this.id = id;
        this.address = session;
        this.path = `/sessions/${session.sessionId}/jobs/${encodeURIComponent(id)}`;
    }

    /** How it is now, with its output so far. */
    status(): Promise<JobResult> {
        return supervisorAnswer<JobResult>(this.address, 'GET', this.path);
    }

    /** Resolves once it has ended, however it did; with `timeout` (ms), with how it is after that long at the latest. */
    async wait(options: { timeout?: number | undefined } = {}): Promise<JobResult> {
        const until = options.timeout === undefined ? Infinity : Date.now() + options.timeout;
        for (; ;) {
            const wait = Math.max(0, Math.min(WAIT_MS, until - Date.now()));
            const job = await supervisorAnswer<JobResult>(this.address, 'GET', `${this.path}?wait=${wait}`);
            if ((job.status !== 'queued' && job.status !== 'running') || Date.now() >= until) return job;
        }
    }

    /** One that waits never runs, one that runs is interrupted (true); one that had ended is forgotten (false). */
    async cancel(): Promise<boolean> {
        return (await supervisorAnswer<{ cancelled: boolean }>(this.address, 'DELETE', this.path)).cancelled;
    }
}

/** A session's jobs, the oldest first. */
export async function listJobs(session: SupervisorAddress & { sessionId: string }): Promise<JobInfo[]> {
    return (await supervisorAnswer<{ jobs: JobInfo[] }>(session, 'GET', `/sessions/${session.sessionId}/jobs`)).jobs;
}
