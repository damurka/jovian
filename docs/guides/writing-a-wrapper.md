# A wrapper in another language

Themisto does the managing; a client library only turns its messages into its own language's events and promises. `lib/` is the one for JavaScript. Any language with HTTP, WebSockets and JSON can have another: [`examples/python-client/jovian.py`](../../examples/python-client/jovian.py) is one in Python, under a hundred lines.

The rule: **what a second language would have to write again belongs in Themisto.**

| Themisto does | A wrapper does |
|---|---|
| Finds R, Python and Stata, starts and watches the kernels | Starts Themisto, or is given the address of one that runs |
| Queues what clients run, one at a time, with timeouts, interrupts and `stopOnError` | Sends `execute`, waits for `executed` |
| Keeps the history of a session | Asks for it |
| Lists variables, reads tables, calls R's package and help functions, starts Shiny apps | Sends `ask`, waits for `answer` |
| Installs R and Python packages | Reads the lines of `POST /installs/:what` |
| Keeps output while no client is there, tells clients of restarts | Passes on what arrives |

## What to write

1. **Start Themisto** and read its stdout up to the `supervisorReady` line: the ports and the token ([Protocol](../protocol.md#2-themistos-http-api)). Go on reading stdout and stderr, or send them somewhere: a full pipe stops the process. When done, `POST /shutdown`.
2. **Create a session**: `POST /sessions`, with the token as `Authorization: Bearer <token>`. `{"kernelType":"r"}` is enough. The answer's `options` say what was found.
3. **Connect**: `ws://127.0.0.1:<wsPort>/sessions/<id>/messages?token=<token>`. Send no `Origin` header; some WebSocket libraries do unless told not to. Split each message on newlines: every line is a frame.
4. **Run code**: send `{"type":"execute","id":"…","code":"…","options":{…}}` with an id of your own that is unique. `message` frames whose `parent_msg_id` is that id are its output. The `executed` frame with that id is its end, and comes after all of its output. There is no need to watch for the kernel's `execute_reply` or `status`.
5. **Ask**: send `{"type":"ask","id":"…","what":"variables"}` and wait for the `answer` with that id.
6. **Interrupt**: `{"type":"request","id":"…","channel":"control","msgType":"interrupt_request","content":{}}`.
7. **Input**: a `message` frame with `msg_type` `input_request` is a question; answer with `{"type":"inputReply","value":"…"}`. It comes only for code run with `allowStdin`, except R's questions to the application ([the `'ui'` event](../api/session.md#the-hosts-ui-ui-event)), which carry `jovian_ui` and always need an answer.

## What is easy to miss

- **No timeout is set** unless `options.timeout` says so. (`lib/` sends 30 seconds.)
- **Give up on everything you wait for** at a `kernelExit` or `kernelRestarted` frame: no end or answer follows for it. The same goes for a connection that closes.
- **A `requestError`** with your id also ends the wait: it was refused, and never ran.
- **What a client sent still runs when the client leaves**, the cells that wait in the queue included. How they ended is told to the clients that are there, or kept for the next one. Ignore ids you don't know.
- **The queue is the session's**, not the client's: what another client runs comes first if it was sent first.
- Unknown frame types and fields may be added: ignore them. `GET /` says which version of the API it is.
