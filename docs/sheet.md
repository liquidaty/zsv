# `sheet` CSV viewer

zsv's `sheet` command is a lightweight grid/spreadsheet-like terminal viewer
for tabular data, specifically intended to be useful in situations including:

- working within a terminal window, either on the local computer or a remote
  computer
- spreadsheet program such as Excel or OpenOffice is not installed
- you don't want to wait for a heavy program to load (esp with large files)
- working with large files
- working in a memory-constrained environment

## Features

### General

`sheet` is designed for:

- Minimal memory use (regardless of file size)
- Fast response time (regardless of file size)
- Use in any terminal environment on local or remote machine

### Data input / parsing

`sheet` uses the zsv parser and supports its various options:

- Non-comma delimiter
- Multi-row headers
- UTF8 characters
- "Real-world" CSV including edge cases
- Operating system compatibility: Windows, MacOS, Linux, BSD
  - Web assembly is not yet supported (requires better support for terminal
    emulation and threading)

For more about the parser in general, visit the [README.md](../README.md)

### Application

`sheet` features are in an early stage and still have significant room
for improvement (of existing features) and expansion (of new features).

Current features:

- View & navigate: view a tabular data file as a grid and navigate around
  - a cell value too long for the status bar is shown whole, word-wrapped in the
    middle of the screen, when the cursor rests on the cell
- Undo and redo: cell edits, and row and column inserts and deletes
- Copy: `Ctrl-C` puts the cell under the cursor on the system clipboard
- vim-like key bindings
  - emacs-like key bindings are still experimental
  - both vim- and emacs- key bindings can be improved
- Search: find or filter, by literal text (ignoring case) or regex (PCRE2 syntax)
- SQL: filter by sql expression
- Sort: by any column (numeric-aware) or by a SQL expression
- Large files: quickly opens large files with background indexing after which
  full file can be navigated
- Pivot: generate pivot tables based on unique values or a user-provided SQL
  expression. Current limitations:
  - only generates a frequency count
  - does not offer custom aggregation columns
  - blocks the UI until the entire file has been processed

Other features under current consideration or plan:

- Command history and basic edit operations (Tab-completion of commands is
  already supported)
- Make status-bar messages persist until the next keypress. Today the main loop
  clears the status on every poll, so an error (a bad regex, an unknown command,
  "Not found") is shown for only about 0.2 seconds
- Accept non-ASCII input at prompts on Windows: PDCurses delivers a typed
  character as a UTF-16 code unit, which is not decoded yet, so such input is
  dropped there
- Reorder/remove column(s) or row(s)
- Adjustable column width
- Further performance optimizations
  - parallelized find/filter
  - parallelized indexing
  - transformation internal API: return control after fixed # rows processed
    instead of # rows returned
- Tighter integration with [overwrite](overwrite.md) capabilities
- Comparison
- Write-related features (edit, find/replace etc)

#### Comparison

Within sheet, side-by-side columns can be compared and color-coded by typing
`:compare` and then entering column ranges to compare e.g. `1 v 8` or `1-3 v
8-10` or `City1 v City 2` or `Name vs Name`. Compared cells will be color coded
green if equal or red if different.

<img width="881" height="192" alt="image"
src="https://github.com/user-attachments/assets/6a5c185f-ef2e-4782-a658-dca553b2adb9"
/>

## Can't find what you're looking for?

Feel free to suggest new features by creating a new issue.

# Command list

Press `?` to see a list of commands:

| Key(s)         | Action     | Description                                         |
| -------------- | ---------- | --------------------------------------------------- |
| :q             | quit       | Exit the application (also `:quit`)                 |
| :q!            | quit!      | Exit, discarding unsaved changes                    |
| <ctrl>c        | copy       | Copy the cell under the cursor to the clipboard     |
| i              | cell       | Edit the cell under the cursor (or `:cell <value>`) |
| :w             | write      | Save this buffer as CSV (or `:w <file>`)            |
| :editmode      | editmode   | Type into cells as in a spreadsheet; `Esc` leaves   |
| <esc>          | escape     | Leave the current view or cancel a…                 |
| ^              | first      | Jump to the first column                            |
| $              | last       | Jump to the last column                             |
| <shift><left>  | select-left | Select cells: extend left one column               |
| <shift><right> | select-right | Select cells: extend right one column             |
| k              | up         | Move up one row                                     |
| j              | down       | Move down one row                                   |
| h              | left       | Move left one column                                |
| l              | right      | Move right one column                               |
| <up>           | up         | Move up one row                                     |
| <down>         | down       | Move down one row                                   |
| <left>         | left       | Move left one column                                |
| <right>        | right      | Move right one column                               |
| <tab>          | right      | Move right one column                               |
| <shift><tab>   | left       | Move left one column                                |
| <ctrl>d        | pagedown   | Move down one page                                  |
| <ctrl>u        | pageup     | Move up one page                                    |
| <page up>      | pagedown   | Move down one page                                  |
| <page down>    | pageup     | Move up one page                                    |
| g g            | top        | Jump to the first row                               |
| G              | bottom     | Jump to the last row (nG for specific row e.g. 10G) |
| /              | find       | Find a cell (any case); /re = regex; /re/i…         |
| n              | next       | Find the next match                                 |
| N              | prev       | Find the previous match                             |
| \|             | gotocolumn | Find a column by name and jump to the first match   |
| \\             | gotocolumnnext | Jump to the next column matching the find-column term |
| e              | open       | Open another CSV file                               |
| f              | filter     | Filter rows (any case); /re = regex; /re/i…         |
| F              | filtercol  | Filter on this column                               |
| :              | subcommand | Editor subcommand                                   |
| ?              | help       | Display a list of actions and key-…                 |
| ^J             | <Enter>    | Follow hyperlink (if any)                           |
| ^M             | <Enter>    | Follow hyperlink (if any)                           |
| v              | pivot      | Group rows by the column under the cursor           |
| V              | pivotexpr  | Group rows by a SQL expression, e.g. `:pivotexpr substr(City,1,1)` |
|                | where      | Filter by sql expression                            |
| o              | sort       | Sort rows by the column under the …                 |
| O              | sortdesc   | (alias: sort!) Sort rows…                           |
|                | sortexpr   | Sort rows by SQL expression                         |
|                | hide-column | Hide the column under the cursor, or columns named… |
|                | unhide-column | Unhide all hidden columns, or only those named…   |
| <ctrl>o o, O   | insert-row | Insert an empty row below the cursor (or…           |
| <ctrl>o d d, d r | delete-row | Delete the row under the cursor                   |
| <ctrl>o c, C   | insert-column | Insert an empty column right of the…             |
| <ctrl>o d c    | delete-column | Delete the column under the cursor               |
| :save          | save       | As :w, but does nothing when nothing…               |
| :save-rownum   | save-rownum | As :w, keeping a Row # column that…                |
| u              | undo       | Undo the last cell edit, or row or column…          |
| <ctrl>r        | redo       | Redo what was last undone                           |
| <shift><up>    | select-up  | Select cells: extend up one row                     |
| <shift><down>  | select-down | Select cells: extend down one row                  |

# Quick usage guide

The below examples use the following files. Note that noaa.csv has a 2-row header:

```shell
curl -LO 'https://burntsushi.net/stuff/worldcitiespop_mil.csv'
curl -o noaa.csv 'https://data.pmel.noaa.gov/pmel/erddap/tabledap/pmel_co2_moorings_cb2d_135a_c444.csv?station_id,longitude,latitude,time,SST&time>=2024-01-01'

# some examples use tab-delimited data:
zsv 2tsv noaa.csv > noaa.tsv
```

The term "buffer" is used herein to describe data that is loaded into `sheet`
for viewing.

## Loading a CSV file (into a buffer) for viewing

Run `sheet` and load a file:

```shell
zsv sheet worldcitiespop_mil.csv
```

<img width="649" height="480" alt="image"
src="https://github.com/user-attachments/assets/80f11eae-9971-46d1-8d49-5d8607dc81c7"
/>

To load another file for viewing, press `e` and enter the file name at the
prompt, then press Enter.

You can also use the global parser modifiers to modify how the file is parsed
e.g.

```shell
$ head -5 noaa.tsv  # view raw data

station_id	longitude	latitude	time	SST
	degrees_east	degrees_north	UTC	deg C
cce1	-122.51	33.48	2024-01-01T00:17:00Z	15.771
cce1	-122.51	33.48	2024-01-01T03:17:00Z	15.676
cce1	-122.51	33.48	2024-01-01T06:17:00Z	15.655

$ zsv sheet --header-row-span 2 -t noaa.tsv # open in sheet viewer; combine first 2 rows
```

<img width="628" height="292" alt="image"
src="https://github.com/user-attachments/assets/4c21ff11-f7f9-4182-a73d-531c41fa9528"
/>

## Editing and saving

Press `i` to edit the cell under the cursor. The prompt starts with the current
value; Enter stores the new value and `Esc` cancels. `:cell <value>` sets the cell
without the prompt (quote a value that contains spaces: `:cell "a b"`). Header
cells can be edited to rename a column; row numbers cannot.

Any buffer can be edited: the file you opened, another file opened with `e`, a
filter, sort or pivot result, or the help view. Filters, sorts, pivots and finds
on an edited buffer see the edited values. Rows and columns can be inserted and
deleted in a file you opened and in a filter, sort, `:where` or pivot drill-down result (see
[Inserting and deleting rows and columns](#inserting-and-deleting-rows-and-columns)).
A result's changes stay in that result: the buffer beneath it and the file it came
from keep their data.

`:w` saves the buffer to the file it was opened from; `:w <file>` saves it to
another file. A filter, sort or pivot result prompts for a file name the first
time, and later `:w` commands save to that file. The `Row #` column that a filter,
sort, `:where` or pivot drill-down result adds is left out of the saved file, so the file has the
columns of the data it came from; `:save-rownum [file]` saves the result with that
column, to a file other than the one `:w` saves the result to, and leaves an unnamed
result unnamed. A `Row #` column the opened file has itself is always saved. The help view
prompts every time. `:save [file]` does what `:w` does, except that `:save` without
a file name writes nothing, and says so, when the buffer has a file name and no
changes since it was opened or last saved. The file is written as
CSV: comma-delimited, LF line ends, no byte order mark, and quotes only where a
value needs them.

The new file replaces the old one only once it is completely written. It keeps the
old file's permission bits and, on Linux and macOS, its group. Where you do not
belong to that group, the group gets no more access than others have. The saved
file is owned by you, and other hard links to the old file keep the old contents.
A file saved for the first time gets the permissions your system gives a new file
(your umask). On Linux and macOS, saving through a symbolic link updates the file
it points to; a link to a file that does not exist is refused.

A save is refused, and the file is left as it was, when:
- the file would not read back as the same data, for example a `.tsv` file, or a
  file opened with options such as `-R`, `-t`, `--only-crlf` or
  `--header-row-span`; save to a new `.csv` file instead
- the file is read-only
- another open view reads the same file, or whether it does cannot be determined
- a row has more columns than the parser keeps (`--max-column-count`) or is
  longer than `--max-row-size`, so values would be lost
- a filter or sort result is still being computed

## Edit mode

`:editmode` makes the keyboard type into cells, as in a spreadsheet. The status
line starts with `-- EDIT --` while it is on.

| Key                 | Not typing                          | Typing                     |
| ------------------- | ----------------------------------- | -------------------------- |
| a printable key     | replace the cell's value, start typing | add the character       |
| `F2`                | edit the cell's current value       |                            |
| `Enter`             | move down                           | store the value, move down |
| `Tab`, `Shift-Tab`  | move right, left                    | store the value, move      |
| arrow keys          | move                                | store the value, move      |
| `Shift` + arrow     | select cells (see [Selecting cells](#selecting-cells)) | store the value, then select from this cell |
| `Delete`, `Backspace` | clear the cell                    | (`Backspace`) delete the last character |
| `Ctrl-S`            | save, as `:w` does                  |                            |
| `Ctrl-C`            | copy the cell's value               | copy what has been typed   |
| `Ctrl-V`            | paste into the cell                 | add the copied value       |
| `Ctrl-Z`, `Ctrl-Y`  | undo, redo (see [Undo and redo](#undo-and-redo)) |               |
| `Ctrl-O`            | insert or delete a row or column, undo or redo (see below) |     |
| `Esc`               | end a selection, else leave edit mode | cancel; the cell is unchanged |

`Ctrl-C` in edit mode copies the cell (or, while typing, what has been typed)
both within sheet, for `Ctrl-V` to paste, and to the system clipboard, as it does
outside edit mode; sheet's own copy is what the status reports, and a host with no
clipboard tool says "Copied in sheet; no system clipboard". The value pasted into a
cell with `Ctrl-V` is the copy sheet keeps, which your terminal's own paste can
also read back from the system clipboard. Windows
terminals usually keep `Ctrl-V` (and `Ctrl-C` while text is selected) for the
system clipboard, so there `Ctrl-V` types the system clipboard's text. A cell too
long for sheet to show in full (over 32767
bytes) cannot be copied or edited with `F2` or `i`, and neither key edits a value that is longer than the
screen line or has line breaks; use `:cell "<value>"` outside edit mode for those. Line breaks in a value pasted
while typing become spaces, since typing edits one line. Other keys, such as
`Page Up`/`Page Down`, keep their usual actions. Digits and `:`
are typed into the cell, so leave edit mode with `Esc` to run a command. Store a
value (`Enter`, `Tab` or an arrow key) before pressing `Ctrl-S`. `Alt` combinations,
and function keys the terminal does not describe, arrive as `Esc` followed by
characters: while typing, the `Esc` cancels the edit and the characters start a new
value; otherwise the `Esc` leaves edit mode and the characters act as ordinary keys
(`Alt-f`, for example, then opens the filter prompt).

## Inserting and deleting rows and columns

`Ctrl-O` followed by one or two more keys inserts a row or column beside the cursor,
or deletes the one under it, in edit mode and outside it. While sheet waits for the next key, the
status line lists the keys it takes.

| Keys                    | Action                                     | Command               |
| ----------------------- | ------------------------------------------ | --------------------- |
| `Ctrl-O o`              | insert an empty row below the cursor       | `:insert-row`         |
| `Ctrl-O O`              | insert an empty row above the cursor       | `:insert-row above`   |
| `Ctrl-O d d` (or `d r`) | delete the row under the cursor            | `:delete-row`         |
| `Ctrl-O c`              | insert an empty column right of the cursor | `:insert-column`      |
| `Ctrl-O C`              | insert an empty column left of the cursor  | `:insert-column left` |
| `Ctrl-O d c`            | delete the column under the cursor         | `:delete-column`      |

An inserted row has as many cells as the header, and the cursor moves to its first
visible cell. On the header row, `Ctrl-O O` inserts a new, empty header and `Ctrl-O d d`
deletes the header, so the next row becomes the header. An inserted column is
empty, header included; it is added to every row that has a cell at the cursor's
column, and shorter rows keep their length. `Esc`, or `Ctrl-O` again, cancels a
waiting `Ctrl-O`; any other key cancels it and the status line says so.

As with a cell edit, the file changes only when the buffer is saved. Each insert
or delete writes a full-size temporary copy of the data and blocks until it
completes.

Rows and columns cannot be inserted or deleted:
- in a pivot result or the help view
- to insert a row above, or delete, the header of a view whose first column is
  `Row #` (a filter, sort, `:where` or drill-down result, or a file that starts
  with that column)
- to delete the only row, or the only column other than a `Row #` column
- for columns, while `:compare` highlights differences or with the cursor on the
  row-number column
- where a row would have more columns than the parser keeps (`--max-column-count`)

A delete that would leave only hidden columns on screen shows every column again.

A file saved while its first rows are blank, for example after inserting a row
above the header, opens without those rows: the parser skips blank leading rows
unless `--keep-blank-headers` is given. The status line says so after the save.

## Undo and redo

| Action | Outside edit mode | In edit mode         | In either         | Command |
| ------ | ----------------- | -------------------- | ----------------- | ------- |
| Undo   | `u`               | `Ctrl-Z`             | `Ctrl-O u`        | `:undo` |
| Redo   | `Ctrl-R`          | `Ctrl-Y`             | `Ctrl-O Ctrl-R`   | `:redo` |

Each value stored in a cell and each row or column inserted or deleted is one step.
Undo and redo move the cursor to what changed, and the status line names the step and
how many more there are. A change made after an undo drops the steps that were undone.

Each buffer has its own steps, which last until it closes. Filters, sorts and pivots
open a buffer of their own, so `Esc` closes them and undo does not. Hiding a column is
not a step; use `:unhide-column`.

Steps remain after a save. Undo then changes the buffer, and the file changes at the
next save. A buffer that undo or redo returns to its last saved state has no unsaved
changes.

Undo of an insert or delete uses the temporary copy of the data from before it. A buffer
keeps up to 1 GB of these copies. Past that, the oldest steps are dropped, though the
latest insert or delete can always be undone. The first save over the opened file after
an insert or delete also copies the old file, so that undo can go back to it. If that
copy cannot be made or kept, the status line says that older undo steps were
dropped. The copies are removed when the buffer closes; if sheet is killed, they remain
in the system's temporary directory.

While you type a value, the undo and redo keys do nothing; `Esc` cancels the value.
`:undo` and `:redo` of a column insert or delete are refused while `:compare`
highlights differences.

## Closing a buffer or the application

Press `Esc` to close the current buffer (a filter, sort or pivot result, the help
or errors view, ...) and return to the one beneath it. `Esc` never closes the
last file or data buffer you opened, so it leaves that view in place; type `:q`
(or `:quit`) followed by Enter to close the application. Quitting is
deliberately a command rather than a single keystroke, so it cannot happen by
accident.

A buffer with unsaved changes stays open on the first `Esc`; a second `Esc`
immediately after closes it and discards the changes. While any buffer has unsaved
changes, `:q` asks for confirmation and quits only if you type `yes` in full; `:w`
saves the changes first, and `:q!` quits without asking.

`Ctrl-C` does not quit. Outside edit mode it copies the cell under the cursor to
the system clipboard; inside a prompt it cancels the prompt; in edit mode it
copies the cell there too, keeping a copy within sheet for `Ctrl-V` (see [Edit
mode](#edit-mode)). Outside edit mode, `Ctrl-Z` suspends
sheet to the shell as usual; in edit mode it undoes. In both, `Ctrl-\` still quits at once, without saving.

## Commands and Tab completion

Press `:` to enter a command. Pressing Tab cycles alphabetically through the
commands matching what you have typed so far, wrapping around at the end; with
nothing typed it cycles through every command. For example, `:` then `p` then
Tab yields `pagedown`, `pageup`, `pivot`, `pivotexpr`, and back to `pagedown`.
Editing the text restarts the cycle from the new prefix.

## Navigation

Use arrow keys to move one row or column at a time, `Tab` or `Shift-Tab` to
move one column right or left, or `$`, `^`, `G` or `g g` to move to the last column,
the first column, the last row or the first row, respectively.

## Selecting cells

Hold `Shift` and press an arrow key to select several cells: the selection is the
rectangle from the cell you started on to the cursor. While more than one cell is selected, the status line shows:

| Value        | Meaning                                                              |
| ------------ | -------------------------------------------------------------------- |
| `count`      | number of selected cells that are not blank                          |
| `avg`        | average of the numeric cells (as in Excel, text is left out, so this is not `sum` / `count` when the selection includes text) |
| `sum`        | sum of the numeric cells                                             |
| `min`, `max` | smallest and largest numeric value                                   |

When no selected cell is numeric, only `count` is shown. The row-number column and
hidden columns are not part of a selection. The header row is, if you extend over it.

Values are shown with up to 5 decimal places. A value between -0.001 and 0.001, other
than 0, is shown in scientific notation with 3 significant digits (`1.23E-04`), and a
value of 1E+15 or more with up to 5 decimal places in the same notation.

Any other key ends the selection and then does what it usually does, on the cursor's cell
alone: `Ctrl-C` copies one cell, and `Tab` and `Shift-Tab` move right and left from it. `Esc` only ends the selection.

A cell is numeric if Excel would read its text as a number: `1234.5`, `1,234.56`,
`1.5E-3`, `(5)` (which is -5), `12%` (0.12), `$5` or `€5`, with or without spaces around
it. Dates, times and fractions such as `1/2` are text here. The decimal and thousands
separators are those of your locale (`LC_ALL`, `LC_NUMERIC` or `LANG`; the system
settings on Windows), so with `de_DE.UTF-8` the value `1.234,56` is numeric and
`1,234.56` is text, and the status line shows `1234,56`. A thousands separator must have
at least three digits after it: `1,23` is text.

## Hiding columns

`:hide-column` hides the column under the cursor. `:hide-column <name>...` hides every
column whose header matches any of the given names; names match case-insensitively
(ASCII only, as `:sort`'s column names do), `*` stands for any run of characters
(`:hide-column Pop*`, `:hide-column *id`), and a name containing spaces needs double
quotes (`:hide-column "Accent City"`).

While a buffer has hidden columns the status line ends in `[N hidden]`, and the status text
and the cell value beside it stop where the marker begins (the overlay, after the usual
pause, shows a value that no longer fits in full). On a narrow terminal, where the long
form would leave no room for the value, the marker shortens to `[Nh]`. An open prompt
(`:`, `/`, `Save as`, `Edit:`) takes the footer line; the marker returns when the prompt
closes. The grid and the
arrow / `h` `l` / `^` `$` column movement skip the hidden columns, as do the `|` and `\`
column search and the `/` find and its `n`/`N` repeats (a value that occurs only in a
hidden column reports "not found"). `:unhide-column` unhides every column of the buffer, and
`:unhide-column <name>...` unhides the hidden columns matching a name, with the same
matching rules as `:hide-column`.

Hiding belongs to the view you are looking at. The data is untouched: `:w` saves every
column, and sort, filter, pivot and `:where` read the hidden columns like the rest. A
filter, sort or pivot result opens in a new buffer with every column visible. The
row-number column cannot be hidden: sheet's own, or the `Row #` column that a filter,
sort or pivot result (or any data file whose first column is `Row #`) starts with. At
least one data column always stays on screen: a command that would hide the last one is
refused.

## Viewing a whole cell value

The status bar shows the cursor cell's value, cut off at the right edge of the
screen. Leave the cursor on such a cell for a second and the whole value appears
in the middle of the screen, word-wrapped. Any key removes it: the overlay is
not a mode, so the key you press next does its usual work.

A value longer than the screen can show ends with a count of the lines that do
not fit; the overlay does not scroll, so save the buffer with `:w` to read the
rest. In the compare view the overlay shows the cell under the cursor; move to
the paired column to read that value whole.

## Copying a cell to the clipboard

Outside edit mode, `Ctrl-C` (or `:copy`) copies the value of the cell under the
cursor, line breaks and all, including a cell whose value is longer than the
status line can show. macOS hands the text to `pbcopy`; other Unix systems try
`wl-copy`, then `xclip`, then `xsel`, and the status line says so when none of
them is installed. Windows builds use the Windows clipboard. A cell too long for
the screen buffer (over 32767 bytes) cannot be copied: sheet says "Too long to
copy", as edit mode's `Ctrl-C` does. A cell in the row-number column copies too,
though edit mode refuses to edit that column. The copy lands on the clipboard of
the machine running sheet, which over `ssh` is not the clipboard of the machine in
front of you.

## Status line messages

The status line shows what just happened ("Copied to clipboard", the file a
buffer was saved to, a filter's row count) and then gives way to the usual hint
after a few seconds; a repeated action shows its message again.
`ZSVSHEET_STATUS_TIMEOUT_MS` sets how long such a message stays, in milliseconds,
and 0 keeps each message until another replaces it. An error a command reports
(an unknown command, a column that is not there) clears on the next pass of the
main loop, a fraction of a second later, and a message that reports work in
progress, such as `(building index)`, stays until the work ends. `:quithint`
shows the reminder of how to quit at any time.

## Search syntax

`find` and `filter` take the same search syntax:

| You type   | Meaning                                                                     |
| ---------- | --------------------------------------------------------------------------- |
| `abc`      | literal, ignoring case: cells containing `abc`, `ABC`, `Abc`, ...           |
| `/abc`     | regular expression `abc` (PCRE2 syntax), case-sensitive: how to match exact case |
| `/ab[Cc]/` | regular expression `ab[Cc]`; the closing slash is optional                  |
| `/abc/i`   | regular expression `abc`, ignoring case                                     |
| `\/abc`    | literal, ignoring case: cells containing `/abc`                             |

A literal ignores case on both sides using Unicode simple case mapping, so
`dömitz` finds `DÖMITZ` and `москва` finds `МОСКВА`. This is per-code-point
mapping only: `ss` does not find `ß`, final sigma `ς` is distinct from `σ`, and a
decomposed `o` + combining diaeresis does not match the precomposed `ö`. `I`
folds to `i` (Unicode default, not the Turkish rule); `İ` (U+0130) and the Kelvin
sign `K` (U+212A) fold to `i` and `k`.

Regular expressions never use this rule: they are case-sensitive unless you add
`/i`. That also makes them the way to match a literal in exact case: `/US` finds
`AUSTRIA` but not `Austria`. Escape regex metacharacters when doing so (`/a\.b`, or
`/\Qa.b\E`). A case-sensitive regular expression that matches nothing says so in
the status bar, with a reminder that `/i` ignores case.

The find and filter prompts repeat this summary, e.g. `Find (any case; /re =
regex, exact case):`.

A leading slash starts a regular expression. A trailing slash closes it only
when every character after that slash is a flag letter — so `/http://x` is the
one regular expression `http://x`, not `http:/` with flags. `i`
(case-insensitive) is the only flag; an unrecognized letter, including an
uppercase `I`, means the slash was not a delimiter. To match a pattern that
really does end in a slash plus a flag letter, escape the slash: `/a\/i` is the
regular expression `a\/i` and matches `a/i`.

A `\/` escape is recognized only at the very start; elsewhere a backslash is
passed through to the pattern (or matched literally). An empty regular
expression (`/` or `//`) would match every cell, so it is rejected rather than
run.

Note that a regular expression is matched against each cell on its own, so `^`
and `$` anchor to the start and end of a cell.

When entering a search via a command rather than a prompt (`:filter …`), give it
unquoted and without spaces: the command lexer rejects backslash escapes inside
quotes, and splits on spaces. `\/abc` typed at the `f` prompt works; `:filter
"\/abc"` does not.

## Find

Press `/` and enter a search value to find the next matching cell. Press `n` to
find the next match and `N` the previous one. A search that runs past the last
match, or before the first, continues at the other end and the status line says
so: `search hit BOTTOM, continuing at TOP` for a forward search and
`search hit TOP, continuing at BOTTOM` for a backward one. Matching ignores case
unless you use a regular expression; see [Search syntax](#search-syntax).

## Filter

Press `f` or `F` to apply a global filter, or a filter on only the current
column, respectively. Matching ignores case unless you use a regular expression;
see [Search syntax](#search-syntax).

A filtered buffer's `Row #` column shows original row positions, including for
`:where` on files with a column named `rowid` (same rule as under Sort below).

For example, running a filter of `/^Dö[nm]` on worldcitiespop_mil.csv:

<img width="823" height="350" alt="image"
src="https://github.com/user-attachments/assets/06389c59-7b14-4435-ba81-5b1da62dbc9d"
/>

## Pivot

## Unique values of current column

Move to a column and press `v`, or enter `:pivot`, to generate a pivot table on
the unique values of that column. The cursor starts on the row numbers, which are
not part of an opened file's data and cannot be pivoted on.
For example, after navigating to the Country column in worldcitiespop_mil.csv
and pressing `v`:

<img width="631" height="346" alt="image"
src="https://github.com/user-attachments/assets/a4da2cf7-235c-4a2f-9484-e8b3e4243135"
/>

In the above image, the cursor was moved to the value `ir` because that was the
value under the cursor when the pivot table was generated.

Within the pivot table buffer, you can "drill-down" on any row by navigating to
the row and pressing Enter. For example, from the above image, moving down three
rows to the `je` row with a Count of `18`, then pressing `Enter` opens a new
buffer displaying the underlying 18 rows:

<img width="355" height="425" alt="image"
src="https://github.com/user-attachments/assets/f28118cc-9e31-4c5a-b0f5-75ef8fb2a3d2"
/>

<img width="383" height="422" alt="image"
src="https://github.com/user-attachments/assets/43f1b97f-01d1-4222-a08d-1499f96725df"
/>

A drill-down buffer's `Row #` column shows original row positions, including
for files with a column named `rowid` (same rule as under Sort below).

### Custom values / expression

Press `V`, or enter `:pivotexpr`, to generate a pivot table based on a custom SQL
expression. The prompt shows an example that uses the column under the cursor,
such as `substr([City],1,1)`, which counts rows by the first letter of City.
The expression can also follow the command: `:pivotexpr substr(City,1,1)`.

Put a column name that contains spaces in brackets, e.g. `length([Accent City])`.
When the expression follows the command, `"` quoting is consumed and whitespace
runs collapse, as with `:sortexpr`.

For example, after loading worldcitiespop_mil.csv and pressing `V`, then entering
`case when latitude > 35 then '>35' else '<=35' end`:

<img width="643" height="91" alt="image"
src="https://github.com/user-attachments/assets/6379d227-a796-43f9-93bf-8f98d3d0cf48"
/>

## Sort

Press `o` to sort rows ascending by the column under the cursor, or `O` to sort
descending. Sorting opens the sorted data as a new buffer (press `Esc` to return
to the unsorted view); the `Row #` column keeps the original row numbers, so
with the cursor on `Row #` (the default position), `o`/`O` orders by original
row number. The same is available as a command:
`:sort [<column>] [asc|desc] [n|f]`, where `<column>` is matched
case-insensitively (quote names containing spaces, e.g. `:sort "Row #" desc`)
and defaults to the column under the cursor. `:sortdesc` (alias `:sort!`, as in
vim) accepts the same arguments; it only differs in its default direction, so
an explicit `asc` overrides it.

Argument grammar: `asc` and `desc` are reserved words, never column names (a
column literally named `asc` is reachable only via the cursor keys), and the
last one given wins. A token made only of the letters `n`/`f` (any case) names
a column when the column slot is still empty and such a column exists —
leftmost wins — and otherwise sets the sort flags below. So with a column named
`n`, `:sort Country n` sorts Country with integer semantics while
`:sort n Country` is a usage error (`n` took the column slot), and `:sort n n`
is the explicit column-then-flag escape hatch. When flags combine, `f` beats
`n`.

Column sorts without a flag use the following policy:

- Cells that are empty, whitespace-only, or missing (short row) always sort
  last, regardless of direction (spreadsheet convention).
- Numeric-looking cells (after trimming, only chars `[0-9.eE+-]` and at least
  one digit) sort numerically as a group before text (after text when
  descending, i.e. descending is the exact reverse of ascending among
  non-blanks).
- Everything else sorts as text, leading/trailing whitespace ignored, with
  ASCII-only case folding (`COLLATE NOCASE` does not fold non-ASCII; documented
  limitation).
- Locale formats are not parsed: `1,234` and `$50` sort as text, not numbers.

### Numeric sort flags: `n` and `f`

- `n` — leading-integer sort, like vim's `:sort n` except the number must
  start the cell (embedded numbers are not extracted: vim reads `item12` as
  12, here it has no leading number). Cells with no leading number sort first
  when ascending — and last when descending, unlike the blank-cell rule above,
  which holds regardless of direction — in original order either way; the rest
  sort by the integer value of their leading digits (`12abc` reads 12, `3.7` reads 3, `1e3` reads 1, `-5` and `+2` read
  signed). `.5` has no leading digit, so it lands in the no-number group —
  first in original order, not "0" — while `0x10` has a leading digit and
  lands in the integer group with value 0. Integers at or beyond 2^63
  saturate and tie, deterministically in original order.
- `f` — float sort by `CAST` to REAL: token-for-token equal to vim 9.1's
  `:sort f` on ordinary decimal tokens (`-5`, `.5`, `+2`, `3.7`, `10`, `1e3`,
  non-numerics), where every cell without a leading decimal float counts as
  0.0 and sorts inline at 0.0. Divergence from vim on strtod extensions: vim
  parses `0x10` as 16.0, `inf` as infinity and `nan` specially, while here
  all three cast to 0.0. `1e400` overflows to infinity and sorts largest.
- Ties under both flags keep original row order in **both** directions —
  deliberately unlike vim, whose `:sort! n` reverses ties along with
  everything else.
- The status bar distinguishes the flags: `(ascending, integer)` for `n`,
  `(ascending, float)` for `f`.
- `:sortexpr` takes no flags; a trailing junk token simply fails to prepare
  and reports a SQL error in the status bar.

### Stability and chained sorts

Sorts are guaranteed stable: equal-key rows keep their original relative order
(a rowid tiebreak, using whichever rowid spelling the file's columns do not
shadow — see the note below — SQLite's sorter happens to behave stably in
every configuration `sheet` can reach, but that behavior is undocumented, so
it is pinned explicitly). Because a sorted buffer's row identity *is* the previous
sort's row order, sorting a sorted buffer is a true secondary sort: sort by A,
then by B, and rows tied on B stay in A-order.

Notes and limitations:

- If the file has duplicate header names, `:sort` takes the deduplicated name
  as shown by SQL (e.g. `a_2` for the second `a`), matching `:where` behavior.
- Row numbers and the stability tiebreak are positional even when the file has
  a column literally named `rowid` (or `_rowid_`/`oid`, any case): the implicit
  SQLite rowid is referenced by whichever of its three spellings the file's
  columns do not shadow. Only a file declaring all three at once falls back to
  the shadowed `rowid` column — deterministic, but no longer positional.
- Each sort writes a full-size temporary copy of the data (deleted when its
  buffer closes) and blocks the UI until complete, like `:where` and pivot.

### Sort by SQL expression

`:sortexpr <SQL expression> [asc|desc]` sorts by an arbitrary SQL expression,
e.g. `:sortexpr length(City) desc`. Unlike column sorts, the direction applies
to the raw expression only — the blank-last/numeric-first policy above is *not*
applied, since the expression itself defines the ordering. When typed with
arguments after `:sortexpr`, the command lexer consumes `"` quoting and
collapses whitespace runs, so double-quoted identifiers and doubled spaces
inside `'...'` string literals do not survive; enter the expression at the bare
`:sortexpr` prompt for those (single quotes are not special to the lexer, so
`'New York'` survives either way).

## Viewing / clearing errors

If any parsing errors occur, the status bar will indicate with a message `? for
help, :errors for errors`. Entering the command `:errors` will show the list of
errors, and entering the command `:errors-clear` will clear the errors and reset
the status bar.
