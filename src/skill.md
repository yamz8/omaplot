---
name: omaplot
description: |
  Graph math functions with Omaplot: draw y = f(x) as a PNG or SVG image, compute
  values, or open curves in the app's window. Use when asked to plot, graph,
  or sketch a function or formula, compare functions visually, or evaluate one
  over a range of x. Not for charts of data.
---

# Omaplot

Omaplot graphs functions of x. The `omaplot` command draws and evaluates them
without a display; `omaplot open` shows them to the person in a window.

```sh
omaplot check 'sin(x) / x' 'x^2 - 3'                    # can each be graphed? if not, what is wrong and where
omaplot eval 'x^2 - 3' --x -1.5 --x 2                   # y for each x, tab-separated
omaplot eval 'exp(-x)' --from 0 --to 5 --steps 10       # 11 points, both ends included
omaplot render 'sin(x)' '-x^2' -o graph.png             # one curve each, in different colors
omaplot open 'sin(x)' 'cos(x)'                          # the window; needs their desktop, so do not wait on it
omaplot skill install                                   # install this skill
```

- Every command but `open` takes `--json`, exits 0 on success and 1 on failure,
  and writes errors to stderr. `omaplot help <command>` lists its options.
- In JSON, y is `null` where the function is undefined or infinite.
- An expression or a value may start with a minus. Put `--` before one that
  starts with two.

## Rendering

- The file ends in `.png` or `.svg`; an existing one is replaced.
- `--size 1200x800`, and `--scale 2` for a hi-dpi PNG.
- `--x-min -5 --x-max 5` sets the range of x, -10 to 10 by default. The y range
  fits the curves unless `--y-min` and `--y-max` set it.
- `--theme dark` or `light` for a fixed look; otherwise it is the desktop's theme.
- `--json` reports the view used and each curve's color, for a legend: the
  picture has none. View the image before handing it over.

## Expressions

- The variable is `x`; a leading `y =` or `f(x) =` is allowed. Decimals take a period.
- `+ - * / ^`, parentheses, and `|x|`. `2x`, `3(x + 1)`, and `x sin(x)` multiply.
  `-x^2` is `-(x^2)`, and `2^3^2` is `2^(3^2)`.
- Constants: `pi`, `e`, `tau`. Angles are in radians.
- Trigonometry: `sin cos tan sec csc cot`, `asin acos atan`, `atan2(y, x)`.
- Hyperbolic: `sinh cosh tanh sech csch coth`, `asinh acosh atanh`.
- Roots and logarithms: `sqrt cbrt exp ln log2`, `log` in base 10, `hypot(a, b)`.
- Rounding: `abs sign floor ceil round trunc`, `mod(a, b)`, `min(a, b, ...)`, `max(a, b, ...)`.
- No other variables, piecewise definitions, or implicit equations such as `x^2 + y^2 = 1`.
