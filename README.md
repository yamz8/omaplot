# Omaplot

A graphing app for Omarchy. Type functions of x, such as `sin(x) / x` or `x^2 - 3`, into a list and see their curves beside it. Move and zoom the graph, then export it as a PNG or SVG. The window follows the Omarchy theme.

Built with C++ and Qt Quick, compiled to a single executable.

<img width="800" alt="Omaplot with four functions in its list and their curves on the graph" src="screenshots/omaplot.png" />

## What you can type

Expressions are ordinary math in one variable, `x`.

| | |
| --- | --- |
| Operators | `+` `-` `*` `/` `^` `( )` |
| Multiplication without `*` | `2x`, `3x^2`, `(x+1)(x-1)`, `x sin(x)` |
| Absolute value | `\|x\|` or `abs(x)` |
| Constants | `pi` `e` `tau` |
| Trigonometry, in radians | `sin` `cos` `tan` `sec` `csc` `cot` `asin` `acos` `atan` `atan2` |
| Hyperbolic | `sinh` `cosh` `tanh` `sech` `csch` `coth` `asinh` `acosh` `atanh` |
| Roots, powers, logarithms | `sqrt` `cbrt` `exp` `ln` `log` (base 10) `log2` |
| Rounding and sign | `abs` `sign` `floor` `ceil` `round` `trunc` |
| Several values | `min` `max` `mod` `hypot`, as in `max(0, sin(x))` |

Some examples:

```text
2x^2 - 3x + 1
e^(-x^2)
sqrt(9 - x^2)
|x| / 2 + sin(x)
```

A few other ways of writing things work too:

- `y =` or `f(x) =` in front is fine.
- `sin x` and `sin 2x` need no parentheses, and `sin^2(x)` is the square of `sin(x)`.
- Pasted symbols are understood: `x²`, `√x`, `π`, `×`, `÷`, `·`.
- Capitals, `**` for a power, and longer names such as `arcsin` and `log10` are fine.

A few things to watch for:

- `-x^2` means `-(x^2)`.
- Multiplying without `*` works just like `*`: `1/2x` is `x/2`, and `e^2x` is `(e^2)x`. Write `1/(2x)` and `e^(2x)`.
- `x^(1/3)` has no values below zero. Use `cbrt(x)`.
- Decimals take a period.

When an expression can't be read, Omaplot says what is wrong with it. When none of a function's curve is in the part of the graph you are looking at, its row says *Nothing in view*.

## Shortcuts

Just type: the first character starts a function. On an empty list you can also pick one of the examples with Tab and Return. Space adds a blank function, and Return finishes it and gives the keys back to the graph.

The curve follows what you type, and appears, dimmed, even before the closing parenthesis. While what you are typing can't be read at all, the last curve stays on the graph, dimmed, until it can or you leave the field.

Once there is a function, `F`, `H`, `0`, `+`, `-` and `=` are commands, but you can still just type a function that begins with one of them, such as `floor(x)` or `-x^2`: when the next character follows right away, the command is taken back. If you type slowly, press Space first. `Q` always quits.

| Where | Key | Action |
| --- | --- | --- |
| Graph | Type | Start a function |
| Graph | Space | Add a function |
| Graph | Return | Edit the selected function |
| Graph | Tab / Shift+Tab | Select the next / previous function |
| Graph | H | Hide or show the selected function |
| Graph | Delete, Backspace | Remove the selected function |
| Graph | ← → ↑ ↓ | Move the graph |
| Graph | + / − | Zoom in / out |
| Graph | 0, Home | Reset the view |
| Graph | F | Fit the y axis to the functions |
| Graph | Ctrl+Z / Ctrl+Shift+Z, Ctrl+Y | Undo / redo |
| Graph | Esc | Close help or a message |
| Graph | ? | Show or hide the shortcuts |
| Graph | Q | Quit |
| Typing | Return, Esc | Finish, back to the graph |
| Typing | ↑ ↓, Shift+Tab / Tab | Edit the previous / next function |
| Anywhere | F1 | Show or hide the shortcuts |
| Anywhere | Ctrl+E | Export image |
| Anywhere | Ctrl+Q | Quit |

Undo takes back the last thing you did, whether that was a change to your functions or a jump of the view with `F`, `0` or Home. Moving and zooming the graph yourself is not undone.

`F` fits the y axis so that as many of the functions as possible can be read. One that dwarfs the others, like `e^x` beside `sin(x)`, runs off the edge instead of flattening them.

With the mouse:

- **Point at a curve** to read x and y on it. The numbers are in a corner of the graph, beside the function's color. Anywhere else on the graph, you read the selected function.
- **Click a curve** to select its function.
- **Drag** the graph to move it.
- **Scroll** to zoom about the pointer. Shift+scroll zooms only the x axis, Ctrl+scroll only the y axis. Pinching on a touchpad zooms too.
- **Scroll sideways** to move the graph left and right.
- **Click a function's dot** to hide or show it.

Everything is saved automatically: your functions and the view come back the next time you open Omaplot. Opening Omaplot again while it is running brings you back to the window you have.

## Command line

Except for `open`, Omaplot's commands need no display, so a script or an AI agent can check, evaluate, and draw functions. Each takes `--json`, exits 0 on success and 1 on failure, and writes errors to stderr. `omaplot help <command>` lists its options.

```sh
omaplot open 'sin(x)' 'x^2 - 3'                      # open the window, or the one already open, with these added
omaplot check 'sin(x) / x'                           # can it be graphed? if not, what is wrong and where
omaplot eval 'x^2 - 3' --x -1.5 --x 2                # y for each x
omaplot eval 'exp(-x)' --from 0 --to 5 --steps 10    # y across a range, both ends included
omaplot render 'sin(x)' '-x^2' -o graph.png          # or graph.svg
omaplot skill install                                # teach your coding agents about Omaplot
```

`render` draws x from -10 to 10 and fits y to the curves, unless `--x-min`, `--x-max`, `--y-min`, and `--y-max` say otherwise. It uses the desktop's theme, or `--theme dark` or `light`. Set the size with `--size 1200x800`, and add `--scale 2` for a hi-dpi PNG.

`skill install` copies a short skill to `~/.agents/skills/omaplot/`, and links it into `~/.claude/skills/` if you use Claude Code.

## Install

Omaplot has no release or Omarchy package yet. For now, build it from a checkout and install it for your own user:

```sh
git clone https://github.com/yamz8/omaplot
cd omaplot
bin/build
cmake --install build --prefix ~/.local
```

That puts **Omaplot** in the app launcher and `omaplot` in `~/.local/bin`.

## Requirements

Omaplot is made for Omarchy.

- Qt 6: `qt6-base`, `qt6-declarative`, `qt6-svg`, and `qt6-wayland`
- `xdg-desktop-portal` and a portal backend, for the Export dialog
- `cmake`, `make`, and a C++17 compiler, to build it

## Build

```sh
bin/build
```

This produces a single `omaplot` binary in `build/`.

## Test

```sh
bin/test
```

Builds the app and runs every `tests/*_tests.cpp` through `ctest`, offscreen, so no windows open. Arguments go to `ctest`: `bin/test -R expression` runs only the expression tests.

## Languages

Omaplot speaks English and Danish. It follows the language picked in Omarchy and switches as soon as you pick another.

The translations are in `src/i18n/`. To add one, copy `en.json`, which lists every string, to `<code>.json` and translate the right-hand side, and list the file in `src/resources.qrc`.

## License

MIT. See `LICENSE`.
