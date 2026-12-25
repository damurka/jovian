# The notebook page

Write and run notebooks in your browser, with R, Python or Stata. There is nothing more to install: Themisto serves the page itself, and your work is saved as ordinary `.ipynb` files.

![A notebook in the browser: menus and tools at the top, the outline at the left, R cells with a table and a plot, and the variables at the right](images/notebook.png)

> [!NOTE]
> The page needs Jovian 0.3.0 or newer.

## Start it

```bash
themisto --notebook --port 8899 --root-dir ~/work
```

1. Themisto prints a line of JSON with its `url` and `token`.
2. Open `http://127.0.0.1:8899/notebook/` and log in with the token, or with a [password](server.md#who-gets-in) if you set one.
3. Click a moon under **Start a notebook**, or open a file from the list.

`themisto` is in the npm package for your platform: `node_modules/@damurka/jovian-<platform>/bin`.

## The start page

![The start page: a moon for each language, the notebooks that are still running, and the list of files](images/notebook-start.png)

| To | Do |
|---|---|
| Start a notebook | Click its language under **Start a notebook** |
| Free a kernel's memory | Click **Shut down** beside it under **Still running** |
| Add your files | Click **Upload files**, or drop them on the page |
| Rename, move, copy, download or delete | Open the ⋯ menu of the file |
| Edit a script or other text file | Click it. Pictures open too |

Click **Jovian** at the top left to come back here from a notebook.

> [!NOTE]
> A deleted file is gone for good, and only an empty folder can be deleted.

## What a notebook does

- **Runs cells** and shows text, plots, HTML, maths and errors.
- **Completes names** as you type, and shows help with Shift+Tab. Both come from the kernel, so they work once it runs and is free.
- **Asks your questions.** `input()`, `readline()` and `getpass()` are answered below their cell.
- **Keeps going.** The kernel starts with the first cell you run and stays when you close the page. Open the notebook again and your variables are there.
- **Follows your system** in light or dark, or stays as you choose.

## Find your way around

| Where | What is there |
|---|---|
| **Menus** at the top | Everything the page can do, with its keys |
| **Left side** | *Outline*: your headings, click one to go there. *Files*: the folder of the notebook |
| **The line of moons** | One for each code cell. Click it to run the cell. Its number says in which order the cells were run, as in Jupyter: after 17 comes 18, wherever the cell is. It is hollow and empty until the cell has run, orange with a * while it runs, and red when it failed |
| **Right side** | *Variables* and *Help* |
| **The moon at the top right** | The kernel: what it does now, and its menu |

Looking for something? Press Ctrl+Shift+C and type what you want, for example `clear`.

On a phone, the menus are behind **⋯**.

When a cell fails, the cells that wait behind it are skipped, because they often need its result. They say so, and you can run any of them yourself. To let the others go on, choose the cell and **Run → Go on if this cell fails**: this is Jupyter's tag `raises-exception`, and Jupyter follows it, too.

Point at an output for its buttons: copy it, hide it, or save or enlarge a picture.

## Look at your data

1. Run a cell that makes something, for example `cars <- datasets::cars`.
2. Click its name under **Variables**. For a table you see each column, with its range and how its values are spread.
3. Click **Open as a table** to see the rows.

The list is brought up to date when a cell has run. In Stata it shows the variables of the dataset in memory.

> [!NOTE]
> Variables come from Themisto. On a Jupyter Server the page says that it can't list them.

## Change many cells at once

| To | Do |
|---|---|
| Undo anything you did to the cells | Press Z when a cell is chosen, or **Edit → Undo** |
| Split a cell in two | Put the cursor there, and press Ctrl+Shift+- |
| Put two together | **Merge with next**, in the cell's corner |
| Move cells to another notebook | Cut or copy them (X or C), open the other one, and paste (V) |
| Find and replace in all cells | Ctrl+F |
| Fold a section away | Point at its heading, and click the arrow |
| Hide code or output | The **View** menu. The file remembers it, and Jupyter understands it |

## Share it

In the **File** menu:

- **Export as a web page:** one file that opens in any browser. Your readers need neither Jovian nor R. Pictures that are files beside the notebook still need the server.
- **Export as a script:** your code, with your text as comments.
- **Print, or save as PDF:** choose *Save as PDF* in the window your browser shows.
- **Download notebook:** the `.ipynb` file.

## Code, text or raw

Choose the kind under **Cell** at the top.

| Kind | Use it for | What happens |
|---|---|---|
| **Code** | R, Python or Stata | It runs, and its output shows below |
| **Text** | Explaining your work | Your Markdown is shown as headings, lists, links and maths |
| **Raw** | Notes for another program, such as a converter | Nothing: it is never run or formatted |

To add text:

1. Press **+ Text**, at the top or below the last cell.
2. Write it, for example `## Results` or `**bold**`. The buttons below the text put the signs in for you.
3. Press **Done**, or Shift+Enter. Click the text to change it. Each new line is shown as one.

## Keys

The menus show them, and **Help → Keys** lists them all.

| Key | Does |
|---|---|
| Shift+Enter | Run, and go to the next cell |
| Ctrl+Enter | Run |
| Alt+Enter | Run, and make a cell below |
| Ctrl+S | Save |
| Ctrl+F | Find and replace |
| Ctrl+Shift+C | All commands |
| Tab | Complete, or indent |
| Shift+Tab | Help on what is at the cursor |
| Escape | Leave the text, for the keys below |
| A, B | New cell above, below |
| X, C, V | Cut, copy, paste below |
| D D | Delete the cell |
| Z | Undo the last change to the cells |
| Y, M | Make it code, or text |
| Shift+M | Merge it with the next |
| L | Line numbers |
| I I | Stop the running code |
| 0 0 | Restart the kernel |

## Saving

The page saves by itself, about ten seconds after a change and when you go to another file. The word beside the name says whether it is **Saved**.

To save only when you say so, turn off **Save by itself** in the **File** menu. The page then asks before it leaves changes behind. Text files such as scripts are always saved by hand: press Ctrl+S.

If the file was changed elsewhere since you opened it, the page doesn't write over it: you choose which version stays. Anything in a file that the page doesn't know is written back as it was.

The first time it saves, the page keeps the file as it was before. To return to it, choose **File → Go back to the earlier version**.

## Is it safe to open someone's notebook?

Opening one is: its HTML and scripts run in a frame that can reach neither the page nor the server. Running its code is another matter, because code can do what you can do. Run it only if you trust it.

## For a class or a team

JupyterHub can give everyone this page, with a login and a server of their own: see [Under JupyterHub](jupyter-server.md#under-jupyterhub).

## On a Jupyter Server

The same page works on a Jupyter Server, with the kernels it has. Give the server the page's folder, `bin/notebook` in the npm package for your platform:

```bash
jupyter server --ServerApp.extra_static_paths=<folder of the page>
```

Then open `/static/index.html`.

## Good to know

- After a reload, a cell that was waiting for input can't be answered any more. Restart the kernel.
- There is no terminal in the page.
- `--notebook` can't be used together with `--apps`.
- To reach the page from another computer, see [Themisto as a server](server.md#from-other-machines).
