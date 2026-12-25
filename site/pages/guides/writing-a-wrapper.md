# A wrapper in another language

Use Jovian from Python, C#, Go or anything else with HTTP and JSON. Themisto does the work, so a wrapper is small: [the one in Python](../../../examples/README.md#a-client-in-python) is about a hundred lines.

## Try it with curl

Start Themisto. It prints a line of JSON with its ports and its token:

```bash
JOVIAN_SUPERVISOR_TOKEN=<your token> themisto --port 8899
```

In another terminal, create a session:

```bash
TOKEN=<your token>
curl -H "Authorization: Bearer $TOKEN" -d '{"kernelType":"r"}' http://127.0.0.1:8899/sessions
```

Take the `sessionId` from the answer, and run code:

```bash
curl -H "Authorization: Bearer $TOKEN" -d '{"code":"summary(cars)"}' http://127.0.0.1:8899/sessions/<sessionId>/execute
```

The answer has everything the code produced. For many programs this is enough.

| You want | Then |
|---|---|
| The output as it comes | Add `"stream": true` |
| Not to wait at all | Send to `/jobs` instead of `/execute` |
| To answer `readline()`, complete names, use comms, or see what others run | Use the WebSocket, below |

[Protocol](../protocol.md#post-sessionsidexecute-and-jobs) has all of it.

## Build the full one

```mermaid
sequenceDiagram
    participant W as Your wrapper
    participant T as Themisto
    W->>T: start it
    T-->>W: supervisorReady { ports, token }
    W->>T: POST /sessions
    T-->>W: { sessionId, options }
    W->>T: WebSocket /sessions/:id/messages
    W->>T: execute { id, code }
    T-->>W: message, message, …
    T-->>W: executed { id, status }
```

1. **Start Themisto**, and read its stdout up to the `supervisorReady` line. It has the ports and the token. Keep reading stdout and stderr, or send them to a file: a full pipe stops the process.
2. **Create a session** with `POST /sessions`. `{"kernelType":"r"}` is enough. The answer's `options` say which R was found.
3. **Connect** to `ws://127.0.0.1:<wsPort>/sessions/<id>/messages?token=<token>`. Split what arrives at newlines: every line is a frame. Send no `Origin` header; some libraries do unless told not to.
4. **Run code.** Send this, with an id of your own:

   ```json
   {"type": "execute", "id": "1", "code": "1 + 1", "options": {}}
   ```

   Its output is in the `message` frames whose `parent_msg_id` is your id. `executed` with your id comes last, and is the end.
5. **When you are done**, send `POST /shutdown`.

Your program may crash, too. Start Themisto with `--end-with-stdin` and a pipe as its standard input that you never close: it then ends with your program, however that ends.

Then add what you need:

| For | Send |
|---|---|
| Interrupting | `{"type":"request","id":"2","channel":"control","msgType":"interrupt_request","content":{}}` |
| Variables, tables, packages, Shiny | `{"type":"ask","id":"3","what":"variables"}`, and wait for `answer` |
| Answering a question | `{"type":"inputReply","value":"Ada"}`, after a `message` with `msg_type` `input_request` |

Questions come only for code run with `allowStdin`. The exception is what [R asks your app](../api/session.md#the-hosts-ui-ui-event): it carries `jovian_ui`, and always needs an answer.

## What is easy to miss

- **Set a timeout.** There is none unless `options.timeout` says so. The JavaScript library sends 30 seconds.
- **Stop waiting when the kernel goes.** After `kernelExit`, `kernelRestarted`, or a closed connection, no more ends or answers come.
- **`requestError` with your id is an end too.** The code never ran.
- **Ignore ids and frames you don't know.** Other clients run code in the same session, and new kinds of frame may come. `GET /` tells the version of the API.
- **Leaving stops nothing.** What you sent still runs, and its end is kept for the next client.
- **The queue belongs to the session.** Code that another client sent first runs first.

## What Themisto does for you

The rule: **what a second language would have to write again belongs in Themisto.** So don't write these yourself:

- finding R, Python and Stata, starting them and watching them
- the queue, timeouts, interrupts and `stopOnError`
- history, also on disk
- installing R and Python packages: `POST /installs/:what`
- listing variables, reading tables, R's help
- kernels started ahead, limits, and Shiny apps
- keeping output while no client is there
