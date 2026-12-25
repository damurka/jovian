"""A Jovian client in Python, to show how little one has to do: Themisto finds R, Python and Stata, queues and times
what runs, remembers it and starts Shiny apps. See site/pages/guides/writing-a-wrapper.md.

    pip install websocket-client
    python examples/python-client/jovian.py dist/native/Release/themisto
"""
import json
import os
import subprocess
import sys
import urllib.request
import uuid

import websocket


class Jovian:
    """Starts Themisto. (One that already runs needs only its address and token.)"""

    def __init__(self, themisto):
        self.process = subprocess.Popen([os.path.abspath(themisto)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding='utf-8')
        for line in self.process.stdout:
            if '"supervisorReady"' in line:
                self.ready = json.loads(line)
                break
        else:
            raise RuntimeError('Themisto ended before it was ready')

    def request(self, method, path, body=None):
        request = urllib.request.Request(
            f"http://127.0.0.1:{self.ready['httpPort']}{path}", method=method,
            data=None if body is None else json.dumps(body).encode(),
            headers={'Authorization': f"Bearer {self.ready['token']}"})
        with urllib.request.urlopen(request) as response:
            return json.load(response)

    def session(self, **options):
        return Session(self, self.request('POST', '/sessions', options))

    def close(self):
        self.request('POST', '/shutdown')
        self.process.wait()


class Session:
    def __init__(self, jovian, info):
        self.jovian, self.id = jovian, info['sessionId']
        url = f"ws://127.0.0.1:{jovian.ready['wsPort']}/sessions/{self.id}/messages?token={jovian.ready['token']}"
        self.socket = websocket.create_connection(url, suppress_origin=True)

    def execute(self, code, on_message=lambda message: None, **options):
        """How it ended; `on_message` gets what the kernel sends meanwhile."""
        return self._send('executed', on_message, type='execute', code=code, options=options)

    def submit(self, code, **options):
        """Runs it with nobody waiting; job() has what came of it, also for another client."""
        return self.jovian.request('POST', f'/sessions/{self.id}/jobs', {'code': code, **options})['id']

    def job(self, id, wait=0):
        return self.jovian.request('GET', f'/sessions/{self.id}/jobs/{id}?wait={wait}')

    def ask(self, what, **args):
        answer = self._send('answer', lambda message: None, type='ask', what=what, args=args)
        if 'error' in answer:
            raise RuntimeError(answer['error'])
        return answer['result']

    def _send(self, last, on_message, **frame):
        id = str(uuid.uuid4())
        self.socket.send(json.dumps({'id': id, **frame}))
        while True:
            for line in self.socket.recv().split('\n'):
                if not line:
                    continue
                got = json.loads(line)
                if got['type'] == 'message' and got['parent_msg_id'] == id:
                    on_message(got)
                elif got['type'] == last and got['id'] == id:
                    return got
                elif got['type'] in ('kernelExit', 'kernelRestarted') or (got['type'] == 'requestError' and got['id'] == id):
                    raise RuntimeError(got.get('error') or got.get('reason') or 'the kernel was restarted')


if __name__ == '__main__':
    def show(message):
        if message['msg_type'] == 'stream':
            print(message['content']['text'], end='')

    jovian = Jovian(sys.argv[1])
    try:
        r = jovian.session(kernelType='r')
        print(r.execute('x <- 6 * 7; cat("x is", x, "\\n")', show)['status'])
        print(r.execute('Sys.sleep(60)', timeout=500)['error'])
        print([(v['name'], v['type'], v['summary']) for v in r.ask('variables')])
        print([entry['code'] for entry in r.ask('history')])
        job = r.job(r.submit('cat("in the background")'), wait=10000)
        print(job['status'], job['output'][0]['text'])
    finally:
        jovian.close()
