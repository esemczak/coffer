#!/usr/bin/env python3
"""Check tests/vim_table.txt, the table tst_vimtext reads, against the real nvim.

Usage: tests/check_vim_table.py [table]
Exits 1 and lists the rows where nvim gives something else.
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

# Runs every case in one nvim. "silent!" keeps a failing command from throwing
# away the keys after it; "t" makes each command its own undo step, as typed.
RUNNER = r"""
local folder = ...
local cases = vim.json.decode(table.concat(vim.fn.readfile(folder .. '/cases.json'), '\n'))
local results = {}
-- Options VimText leaves out; see the table's header.
vim.o.autoindent = false
vim.o.smarttab = false
vim.o.tabstop = 1 -- so that columns are characters
for index, case in ipairs(cases) do
  vim.cmd('silent! enew!')
  vim.bo.undolevels = -1
  vim.api.nvim_buf_set_lines(0, 0, -1, true, case.lines)
  vim.bo.undolevels = 1000
  vim.api.nvim_win_set_cursor(0, { case.row, case.col })
  vim.fn.setreg('"', '')
  vim.fn.setcharsearch({ char = '' })
  vim.g.keys = vim.api.nvim_replace_termcodes(case.keys, true, false, true)
  vim.cmd("silent! call feedkeys(g:keys, 'xt')")
  local cursor = vim.api.nvim_win_get_cursor(0)
  results[index] = { lines = vim.api.nvim_buf_get_lines(0, 0, -1, true), row = cursor[1], col = cursor[2] }
  vim.cmd('silent! execute "normal! \\<Esc>"')
end
vim.fn.writefile({ vim.json.encode(results) }, folder .. '/results.json')
"""


def plain(cell):
    return cell.replace("⏎", "\n").replace("␣", " ").replace("⇥", "\t")


def shown(result):
    lines = [line.encode() for line in result["lines"]]
    row, col = result["row"] - 1, result["col"]
    lines[row] = lines[row][:col] + b"|" + lines[row][col:]
    return b"\n".join(lines).decode()


def read(path):
    """The table's rows: line number, start, keys, expected."""
    rows = []
    for number, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if line and not line.startswith("#"):
            start, keys, expected = line.split("\t")
            rows.append((number, plain(start), keys, plain(expected)))
    return rows


def run(rows):
    """What nvim makes of each (start, keys)."""
    cases = []
    for start, keys in rows:
        before, after = start.split("|")
        row = before.count("\n") + 1
        col = len(before.rpartition("\n")[2].encode())
        cases.append({"lines": (before + after).split("\n"), "row": row, "col": col, "keys": keys})
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "cases.json").write_text(json.dumps(cases), encoding="utf-8")
        Path(folder, "run.lua").write_text(RUNNER, encoding="utf-8")
        subprocess.run(
            ["nvim", "--clean", "--headless", "-n",
             "-c", f"lua assert(loadfile('{folder}/run.lua'))('{folder}')", "-c", "qa!"],
            check=True, timeout=60, stdin=subprocess.DEVNULL, capture_output=True)
        results = json.loads(Path(folder, "results.json").read_text(encoding="utf-8"))
    return [shown(result) for result in results]


def main():
    table = sys.argv[1] if len(sys.argv) > 1 else Path(__file__).with_name("vim_table.txt")
    rows = read(table)
    wrong = 0
    for (number, start, keys, expected), actual in zip(rows, run([row[1:3] for row in rows]), strict=True):
        if actual != expected:
            wrong += 1
            print(f"line {number}: {start!r} {keys}\n  table {expected!r}\n  nvim  {actual!r}")
    print(f"{len(rows)} rows checked, {wrong} differ")
    return 1 if wrong or not rows else 0


if __name__ == "__main__":
    sys.exit(main())
