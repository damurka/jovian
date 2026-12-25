# Run it as a Jupyter server, or under JupyterHub

Themisto, the server in Jovian, speaks the same language as a Jupyter Server. So it can take its place: for one person, for JupyterLab, or for everyone at a JupyterHub.

```mermaid
flowchart LR
    you["Your browser"] -->|notebook page| T["Themisto"]
    lab["JupyterLab"] -->|gateway| T
    hub["JupyterHub"] -->|"one for each person"| T
    T --> r["R"]
    T --> py["Python"]
    T --> st["Stata"]
    T --> other["Kernels installed<br>for Jupyter"]
```

It is one program. It needs no Python and no Jupyter to run.

| You want | Go to |
|---|---|
| Notebooks in your browser, without installing Jupyter | [On its own](#on-its-own) |
| JupyterLab's pages, with Jovian's kernels | [Behind JupyterLab](#behind-jupyterlab) |
| A server for each person of a class or team | [Under JupyterHub](#under-jupyterhub) |
| Only Jovian's R, Python or Stata in the Jupyter you have | [Jovian and Jupyter](jupyter.md) |

`themisto` is in the npm package for your system: `node_modules/@damurka/jovian-<os>-<cpu>/bin`.

## On its own

```bash
themisto --notebook --port 8899 --root-dir ~/work
```

It prints its `url` and `token`. Open `http://127.0.0.1:8899/notebook/`, log in with the token, and write [notebooks](notebook.md).

Programs made for a Jupyter Server can use it at the same address, with the same token. Without the page for people, `--jupyter` is enough:

```bash
JOVIAN_SUPERVISOR_TOKEN=<your token> themisto --jupyter --port 8899 --root-dir ~/work
```

Try it:

```bash
curl -H "Authorization: token <your token>" http://127.0.0.1:8899/api/kernelspecs
```

You see `jovian-r`, `jovian-python` and `jovian-stata`, next to the kernels that are installed for Jupyter.

## Behind JupyterLab

JupyterLab can show its pages and leave the kernels to another server. Start Themisto as above, with a token of your choice. Then start the lab with the same one:

```bash
JUPYTER_GATEWAY_AUTH_TOKEN=<your token> jupyter lab --gateway-url=http://127.0.0.1:8899
```

"R (Jovian)" and "Python (Jovian)" are in the launcher. The files are JupyterLab's own, and the kernels can run on another, stronger computer.

## Under JupyterHub

JupyterHub logs people in and starts a server for each of them. Make that server Themisto, in `jupyterhub_config.py`:

```python
c.Spawner.cmd = ['/path/to/themisto', '--jupyterhub', '--notebook']
```

That is all. After logging in, people are in the notebook page, with an R, Python or Stata of their own.

> [!IMPORTANT]
> Don't leave out `--notebook` if people come with a browser. With `--jupyterhub` alone there are only addresses for programs, and people see a page that says so.

- **Login:** the hub's. Themisto takes its address and secrets from the hub. Logging out at the hub logs out here, too.
- **Idle servers:** the hub learns every five minutes when each was last used, and can stop it. Code that runs counts as use. `JUPYTERHUB_ACTIVITY_INTERVAL`, in seconds, changes how often.
- **Stopping:** when the hub stops a server, code that still runs is ended after about three seconds.
- **Limits:** add `--max-memory-mb` and [others](server.md#limits) to the command.
- **R:** if the hub starts servers with an empty environment, say where R is: `c.Spawner.environment = {'R_HOME': '/usr/lib/R'}`.

You need JupyterHub 3 or newer. `internal_ssl` and access for groups (`access:servers!group=`) are not supported.

**On Kubernetes**, with KubeSpawner:

```python
c.KubeSpawner.cmd = ['themisto', '--jupyterhub', '--notebook']
c.KubeSpawner.mem_limit = '2G'
c.KubeSpawner.args = ['--max-memory-mb', '1500']
```

Your image needs Themisto, and R or Python. [In a container](server.md#in-a-container) has more.

## What is there, and what isn't

| There | Not there |
|---|---|
| Kernels, with their WebSocket | JupyterLab's own pages: put [the lab in front](#behind-jupyterlab) |
| Sessions and kernelspecs | Terminals |
| Files: `/api/contents`, with one checkpoint each, and `/files` | Server extensions |
| `/api`, `/api/status`, `/api/me` | The `v1.kernel.websocket.jupyter.org` message format |

- The files are those below `--root-dir`. That is no wall: a kernel can read any file that you can.
- A Jupyter kernel id is a session id. Your app and a Jupyter client can use [the same session](server.md#several-clients-on-one-kernel).

## What was tested

| With | |
|---|---|
| JupyterLab 4.7, as a gateway | On Linux: R with a plot, and Python |
| JupyterHub 6.3 | On Linux: logging in, starting, stopping, many people at once |
| Kubernetes, KubeSpawner 7.2 | JupyterHub with `--jupyterhub` |

Something else doesn't work with it? [Tell us](https://github.com/damurka/jovian/issues/new/choose).

## Next

- [The notebook page](notebook.md)
- [Security](security.md): what each person can do
- [Let other computers in](server.md#from-other-machines)
