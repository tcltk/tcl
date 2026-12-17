# TIP XXX: Annotations: Word Heads, Call Marks and Notes
	Author:         Florent Merlet <prenom.nom@gmail.com>
	Author:         Claude (Anthropic)
	State:          Draft
	Type:           Project
	Vote:           Pending
	Created:        17-Dec-2026
	Tcl-Version:    9.2
	Keywords:       syntax, annotation, option, pattern, exec, puts, uplevel
	Post-History:
-----

# Abstract

This TIP generalises the `{*}` prefix. A word may carry a **head**, written `{X}word`
(literal) or `"X"word` (substituted). The head never becomes part of the word's value. It
reaches the command that receives the word, which reads it as an option of that word (a
**preposition**) or, on the command word, as an option of the command itself (an
**adverb**). A head that the receiving command does not accept is an error before the call.
A substitution never carries a head, so data can never turn itself into syntax.

    lsearch $L {~}^b[0-9]+$             ;# this pattern is a regular expression
    switch $x {~}^a {...} {eq}* {...}   ;# one pattern kind per branch
    uplevel {^}$n $script               ;# this word is a level, never a guess
    puts {>@}stderr "x = " $x           ;# a channel, then data words
    exec cut "-d " -f1 log {|}sort {>}out.txt   ;# only marked words are redirections
    {-nonewline}puts $s                 ;# an adverb: an option of the command

Three further pieces complete the mechanism: a per-interpreter **registry of meanings**, so
that a sign such as `{~}` means the same thing in every command that accepts it; **notes**, a
second channel of metadata that travels with a value (`{(unit=kg)}5`); and two new **parser
prefixes**, `{|<}` (move a value out of a variable) and `{&}` (the link to a variable).

This TIP is the first of a series. Types (`set {int}x 5`) are TIP 2 and use the head as the
contract of a variable; typed procedures are TIP 3. TIP 1 knows nothing of types: it defines
the syntax, the delivery rule, the strictness rule and the C interface on which they rely.

# Rationale

## Arity freezes commands

When the syntax of a command depends on the number and the position of its words, no word
can become an option any more: any word may be data. Many core commands are frozen for this
reason alone:

* `dict get d ?key ...?` needed a new subcommand for a default (`dict getdef`, TIP 342);
  `lindex list ?index ...?` has the same need and no place for it.
* `lappend v -unique a` appends the word `-unique`. `puts -nonewline` alone prints
  `-nonewline`. `puts ?-nonewline? ?channel? string` can take no further option.
* `uplevel ?level? script` guesses: the manual says "level cannot be defaulted if the first
  command argument is an integer or starts with #", and `uplevel $script` fails when the
  script looks like a level.
* `lsearch`, `string match`, `regexp`, `switch`, `file delete`: the mode applies to every
  pattern at once, and `--` is needed before a pattern that starts with a dash.
* `exec` reads its syntax in its data. An argument `>`, `<x`, `|`, `2>@1` or a final `&` is a
  redirection, so a program can never receive `>` and a value from a variable may redirect
  output. On Windows, the command line is rebuilt by heuristics that no rule can make right
  for every program (the "BatBadBut" family of 2024).

A head adds two places that are never data: the **adverb**, on the word that names the
command, and the **preposition**, on an argument. The arity does not change, so every
existing call keeps its meaning.

## The data never chooses

A head can only be written. `{~}^a` in a script is a regexp; a variable whose value is the
text `{~}^a` is the string `{~}^a`. This one rule removes a whole family of injection bugs:
redirections in `exec`, a level in `uplevel`, a subcommand name in an ensemble, an option in
`puts`. It is also what makes the mechanism cheap and analysable: whether a word carries a
head is a property of the source, visible to the parser, to the compiler and to a static
checker such as Nagelfar.

## Why not more options

An option word (`-regexp`) applies to the whole command and occupies a place in `objv`. A
head applies to one word and occupies no place: a command receives more information without
changing its arity, and a command that ignores heads sees the bare words (EIAS).

# Specification

## 1. Syntax

A word may start with a **head**:

* `{X}word`: a literal head. `X` is any text without a newline; the brace must be followed
  immediately by the word. Today this is the error "extra characters after close-brace".
* `"X"word`: a substituted head. `X` is substituted as in a quoted word. Today this is the
  error "extra characters after close-quote".
* `{*}` keeps its meaning. `{}word` is the empty head (it carries notes, § 6).
* A head cannot be followed by one of `]})=<>!&|?,;~%`, so that `{q}=x` and `"q"=x` remain
  the errors they are today; `""x` is not a head and stays an error.
* `"a"b` does not concatenate, unlike the shell: it is a head `a` on the word `b`.

A head may carry **parameters**, written like the parameters of a type family:
`{<<(enc=utf-8)}$text`, `{~(nocase)}^a`. The text before the parenthesis is the **core**; the
command reads the parameters, with its own grammar, as it reads an option. A command that
reads no parameters refuses them: "unknown parameter "nocase" on {~}: it accepts none".

The parser produces a new token, `TCL_TOKEN_ANNOT` (2048), before the components of the
word. Its `numComponents` is the number of tokens of a substituted head (0 for a literal
one).

## 2. Three kinds of heads

| Kind | Who gives the meaning | Who handles the word | Examples |
|---|---|---|---|
| parser prefix | the core | the parser, before the call | `{*}`, `{|<}`, `{&}` |
| registered meaning | the interpreter (a registry, § 4) | the command, if it accepts it | `{~}`, `{glob}`, `{%}`, `{eq}`, `{==}`, `{<}`, `{<@}`, `{<<}`, `{>}`, `{>>}`, `{>@}`, `{^}` |
| own head | the command alone | the command | `{-nonewline}puts`, the stages of `exec` (`{|}`), `{"}` and `{-raw}` for Windows, the types of TIP 2 |

A parser prefix is made of punctuation only, so that it can never meet a type or a note
name. A parser prefix never applies to the **command word**: there, every head is an adverb
of the command (`{&}exec` runs in the background, `{|<}$x` would be an adverb too).

## 3. Delivery and strictness

**The word envelope.** A head makes a word envelope, a `Tcl_Obj` whose value is the word and
whose internal representation keeps the raw head. Its string is the string of the word: the
head is not part of the value.

**Delivery.** *A substitution delivers the content; only the syntax delivers the envelope.*
`$v`, `[cmd]` and the result of a command never carry a head. The envelope reaches a
command only from a word written with a head, from `{*}` (which quotes the words of a list as
they are) or from the evaluation of a call built by `call` (§ 8).

What a command does with an envelope it receives:

* it **reads** it (`lsearch`, `switch`, a procedure through `mark`): the result is new;
* it **stores** it (`set`, `dict set`): the head is dropped, or resolved by the contract of
  the variable (TIP 2); notes are kept (§ 6);
* it **ignores** it: nothing happens.

**Strictness.** Each command declares its **rection**: the prepositions and adverbs it
accepts. Before the call, the core refuses any head the command does not accept:

    % file delete {~}*.c
    annotation {~} (regular expression) is not accepted by "file"
    % string length {-v}x
    unknown annotation "-v": "string" accepts none
    % lsearch -exact $L {~}x
    pattern kind given twice

Without this rule, a command that does not know `{~}` would silently glob and return a wrong
result. An older interpreter refuses a head it does not know instead of misreading it, so
every future meaning is safe to add. The check runs only when a word envelope is present in
`objv`; without heads the cost is a pointer comparison per substitution (measured with
cachegrind: −0.6 % to +0.4 % instructions on the core benchmarks).

`{--}word` means "this word is not an option" and is accepted by every command: a command
without options trivially satisfies it. It replaces the separate `--` that few commands know.

## 4. The registry of meanings

A **meaning** is an entry of a per-interpreter registry: a sign, a family, the `Tcl_ObjType`
the word is converted to for the call, an operation, and a text for messages and
introspection. A command **adheres** to a meaning through its rection; the strictness rule
does not change. A C command receives the word already read; a procedure that declares the
same adhesion has the operations (`mark match`, § 7).

*An annotation chooses a reading for one call; a type is a reading that lasts.* It is often
said that the internal representation cannot be relied on because of shimmering. Here it is
not relied on, it is **chosen**, word by word, with the same sign from one command to
another. The string does not change, and a literal pattern stays compiled for the next call.
A command that **stores** the word for later (`after`, `trace`, `-command`) needs a value that
carries its own reading: a type (TIP 2) or a verb (TIP 7).

The first wave:

| Sign | Family | Reading | Today |
|---|---|---|---|
| `{~}` | pattern | compiled regular expression | `-regexp` |
| `{glob}`, `{%}` | pattern | glob pattern (`%` is the short sign) | `-glob` |
| `{eq}` | pattern | exact string | `-exact` |
| `{==}` | pattern | numeric comparison | `-integer`, `-real` |
| `{<}` | source | a file path, read for the call | `< f`, `-file` |
| `{<@}` | source | a channel | `<@ chan` |
| `{<<}` | source | the data itself | `<< text`, `-data` |
| `{>}`, `{>>}` | destination | a file, overwritten or appended | `> f`, `>> f` |
| `{>@}` | destination | a channel | `>@ chan` |
| `{^}` | level | a call level (`levelReference`) | the guess of `uplevel` |

`mark meaning` lists the registry; `mark meaning disable|enable SIGN ?CHILD?` withdraws a
meaning everywhere in an interpreter (refused from a safe interpreter: its master sets it).

## 5. The cases shown by this TIP

Each evolution of a command made possible by heads deserves its own TIP. The following are
part of this one as proof of the mechanism.

**Patterns** (`lsearch`, `switch`):

    lsearch $L {~}^b             ;# regexp
    lsearch -all $L {%}*an*      ;# glob
    lsearch {10 9.0 8} {==}9     ;# numeric: 1
    switch $x {~}^a {...} {glob}b* {...} {eq}default {...}

**Levels** (`uplevel`): `uplevel {^}$n $script` takes `$n` as a level, and an invalid level is
"bad level"; `uplevel {--}$script` takes the single argument as the script, a case the core
notes "requires a TIP since currently a single argument is interpreted as a level".

**Sources and destinations** (`puts`). The sources resolve the ambiguity "data, file or
channel" outside `exec`; a destination may be written anywhere among the words, and all
other words are data written one after the other:

    puts {<}notes.txt                    ;# the contents of the file
    puts {<@}$chan                       ;# the rest of the channel, left open
    puts {>@}stderr "x = " $x ", y = " $y
    puts {>}report.txt {<}part1.txt {<}part2.txt

Copies go by blocks, without an intermediate value; `{<(enc=E)}` reads the file in an
encoding. Several data words are allowed only when a head says so (`puts a b c` keeps its
error), and the final newline follows the rule of `puts`. A meaning is never read in the
internal representation: "bonjour " is not a channel because it lacks a `channel` type, but
because the position says so, and the message gives the correction: `can not find channel
named "bonjour ": for data, write {<<}"bonjour " (or give the destination: {>@}stdout)`.

**exec.** One word with a head switches the whole command to **strict reading**: the heads
become its only syntax, every other word is a literal argument, and a syntax error is found
before anything is opened.

    set top [exec cut "-d " -f1 access.log {|}sort {|}uniq -c {|}sort -rn {>}top.txt]
    exec echo ">" {|}cat                        ;# ">" is an argument
    exec prog {<<(enc=utf-8)}$text {2>@}result   ;# stderr joined to the result
    exec wc -l {%}*.c                            ;# the file names; none is an error
    {&}exec server --port 8080                   ;# the adverb: in the background

| Head | Meaning |
|---|---|
| `{|}prog`, `{|&}prog` | a new stage (with the previous stage's stderr) |
| `{<}f`, `{<<}text`, `{<@}chan` | input of the first stage |
| `{>}f`, `{>>}f`, `{>@}chan` | output of the last stage |
| `{2>}f`, `{2>>}f`, `{2>@}chan` | error output of every stage |
| `{>&}f`, `{>>&}f`, `{>&@}chan` | output and error together |
| `{>@}result`, `{2>@}result` | the result; the error joined to the result |
| `{>@}null`, `{2>@}null`, `{<@}null` | the null device |
| `{%}pattern` | the file names matched by the glob pattern (no match: an error) |
| `{<<(enc=X)}`, `{<<(binary)}`, `{>@(enc=X)}result`, `{>@(binary)}result` | the encoding of the two places where `exec` converts text and bytes |

`result` and `null` are reserved channel names: Tcl never names a channel so. Without a head,
`exec` is unchanged.

On Windows, strict reading keeps a list of arguments a list: `exec` rebuilds the command
line with the inverse of the Microsoft C runtime rule for an `.exe`, and with the rules of
`cmd.exe` for a `.bat` or `.cmd` (run as `cmd.exe /d /e:ON /v:OFF /c "..."`, every argument
quoted, `%` and `"` escaped). Three heads say what Tcl cannot guess:

| Head | Meaning | On Unix |
|---|---|---|
| `{%%}NAME` | `"%NAME%"`, expanded by `cmd.exe` (a batch file only) | error |
| `{"}word` | `"word"` as is, for programs whose quotes are syntax | the word |
| `{-raw}text` | inserted as is: the author writes the syntax of the target | error |

**Ensembles.** An option `-simple PREFIX` gives an ensemble a simple form, called without
argument or when the first argument carries `{--}`; an unmarked word is always a subcommand
name. `dict {--}a 1 b 2` is `dict create a 1 b 2`, `dict {--}get 1` a dict with the key
`get`. Today a command cannot be both simple and an ensemble without letting a data word that
happens to be a subcommand name choose.

## 6. Notes

A **note** is metadata that belongs to the value, not to the call. It travels with the value
through `set`, arguments, `return`, lists and dicts, and through commands that return their
argument unchanged (`string cat`, `format`, `regsub` without change); a new computation or a
file does not keep it. Nobody is required to read it.

    set w {(unit=kg)}5
    set w [note set unit=kg 5]
    note get $w                          ;# unit=kg

The text of notes is a forest: `,` separates siblings, `.` descends, `(...)` groups, `=`
gives a value, `"..."` quotes a key. A head and notes combine on one word:
`{{X}(notes)}word`, where the inner braces hold the head and the parentheses the notes. A
note written as a head is refused (`set y {zz}5`: "write {(zz)} for a note"). The command
`note` reads and writes notes; `::tcl::unsupported::annotlost` reports where a core
conversion loses one.

A note is the place for units, provenance (`{(source=network)}`), a translation mark, or a
NULL distinct from the empty string. TIP 4 uses notes for instrumentation (`{@probe}`).

## 7. Procedures: marks

A procedure has no rection by default: it refuses every head, as a C command that declares
none. It declares the marks each parameter accepts, in the head of the parameter:

    proc find {{{string}(~, eq, %)}pattern; {list}items} {
        switch [mark get pattern] {
            ~  { lsearch -regexp $items $pattern }
            eq { lsearch -exact $items $pattern }
            default { lsearch -glob $items $pattern }
        }
    }
    find {~}^a {abc def}
    find {<}x {abc}
      ;# annotation {<} (file name) is not accepted by argument "pattern" of "find":
      ;# must be ~, eq or %

`{(marks)}name` declares marks on an untyped parameter, `{{T}(marks)}name` on a typed one
(TIP 3); adverbs go on the name of the procedure (`proc {(-fast)}p`). A mark may declare the
parameters it accepts: `{(<<.(~,eq,%), <)}f` accepts `{<<}`, `{<<(~)}`, `{<<(eq)}`,
`{<<(%)}` and `{<}` with free parameters. For a variadic `{dict.T}args`, `keys.(...)` and
`values.(...)` declare the marks of keys and values. Methods, constructors and lambdas
declare marks the same way; they are checked when the arguments are bound.

The command `mark` reads the marks of the current call:

| Command | Result |
|---|---|
| `mark` | the adverb of the call |
| `mark get NAME ?TABLE?` | the mark of the word bound to parameter `NAME` (checked against `TABLE`) |
| `mark params NAME` | its parameters, as a dict |
| `mark match NAME STRING` | the comparison its pattern meaning defines |
| `mark meaning ?...?` | the registry (§ 4) |
| `mark admit CMD PREPOSITIONS ?ADVERBS?` | open the rection of a command (provisional) |

A mark is read **by name** (`mark get pattern`, not `mark get $pattern`): a substitution
delivers the content, and this is what makes a mark disposable (`set y $x` does not copy it).
To relay a mark, a procedure writes it again: `lsearch "[mark get pattern]"$pattern $L`, or
quotes its words with `{*}$args`.

## 8. Lists hold data; calls are built by `call`

EIAS has a corollary for heads: **every data is a string** (EDIAS), and **every call is a
list** (ECIAL), but not every string of a list is a call. The commands that build lists
(`list`, `lappend`, `linsert`, `lreplace`, `lset`) refuse a call mark (a registered meaning),
because a list that kept it would behave differently from its own string:

    set l [list lsearch {abc bcd} {~}^b]
    eval $l          ;# would be 1 (the mark is in the list)
    eval "$l "       ;# would be -1 (the same string, read again)

Today this is refused: `annotation {~} (regular expression) is not accepted by "list": a list
holds data; to build a call, use call`. A call is built by `call` (TIP 7): its string is a
command, read back by the command parser, where `{~}^b` is a head again. Types, labels, notes
and local options remain data and are kept by lists. The same check is done in the bytecode
for inline-compiled `list` and `linsert`/`lreplace`.

## 9. Parser prefixes

**`{|<}$var`: move.** Read the variable and set it to the empty string in one step, so that
the value arrives unshared:

    set L [lreplace {|<}$L 0 0 x]     ;# 1.8 ms → 2.4 µs on a million elements

This writes the classic "K" idiom (`$L[set L {}]`), which worked by accident. It is the
script-level counterpart of `Tcl_BounceRefCount`: `Bounce` frees a temporary nobody holds;
`{|<}` drops the reference of a variable to a value it holds. It must be followed by a single
variable substitution ("{|<} must be followed by a variable substitution"); a write trace
fires as for `set x {}`. It is compiled into `::tcl::move NAME ?INDEX?` and token
`TCL_TOKEN_MOVE` (4096).

**`{&}word`: the link.** `{&}word` is the address of what `$word` would read:

| Written | Gives |
|---|---|
| `{&}x` | the link to `x` (`::x`, or `frame:N:x` for a local) |
| `{&}A(k)` | the link to an array element |
| `{&}$n` | the link to the variable named by `$n` |
| `{&}P(cell.next)` | the link stored in a field of a typed value, not followed (TIP 2) |

The result is a link value (type `var.T` of TIP 2, or a plain `var`). It passes a variable by
reference without `upvar` (`incr2 {&}count` for a parameter `{var.int}v`) and gives the
pointer operations of linked structures (TIP 2). It is compiled into `::tcl::link WORD` and
token `TCL_TOKEN_LINK` (8192).

## 10. C interface

    int Tcl_GetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
            const char *const *table, const char *msg, int flags, int *indexPtr);
            /* *indexPtr = -1: no head; a head outside the table: an error
             * "unknown annotation "x": must be ~, eq or ==" */
    Tcl_Obj *Tcl_GetLocalAnnotation(Tcl_Obj *objPtr);    /* the raw head text */
    int Tcl_SetCommandAnnotations(Tcl_Interp *interp, Tcl_Command cmd,
            const char *const *prepositions, const char *const *adverbs);

`Tcl_GetAnnotationFromObj` is modelled on `Tcl_GetIndexFromObj`; it reads the adverb on
`objv[0]` too. With the flag `TCL_ANNOT_PARAMS` it accepts parameters, returned by
`Tcl_GetAnnotationParams` as a dict. The rection declared by `Tcl_SetCommandAnnotations`
serves the check before the call, the messages, introspection and completion.

A version 3 of `Tcl_ObjType` adds a `contentProc`: an envelope delegates to its content what
it does not handle itself, so that core conversions (a number, a pattern, a script, a command
name, an option, a channel, an encoding) read the content and the value keeps its envelope.

# Compatibility

Every new form was a syntax error before: `{X}word` ("extra characters after close-brace")
and `"X"word` ("extra characters after close-quote"). No valid script changes meaning. The
nine core tests that expected the quote error now write `"q"=x`, which stays an error. A bare
`{&}` or `{|<}` word followed by a space is the ordinary word it was.

Commands keep their arity and their behaviour without heads, including `exec`, `puts`,
`uplevel` and `switch`. The `dict` ensemble gains a simple form reachable only with `{--}`.

Extensions see no change unless they read heads: a C command that declares no rection
refuses every head, as an unknown option. An extension type that stores its own internal
representation in a value may still shimmer a typed or annotated value; the fallback is to
hand it a bare copy (`type canonic -value`).

# Reference Implementation

The prototype is the branch `tip-764_tcl90` (Tcl 9.0), as a series of core patches applied in
order (`noyau/ORDRE.txt`) and the files of the annotation and type layers:

| Patch | Contents |
|---|---|
| `jeton-annot-2048` | the token `TCL_TOKEN_ANNOT` |
| `annot-guillemets` | the substituted head `"X"word` |
| `tetes-famille` | heads with parameters |
| `sans-expiration` | the delivery rule (removal of the earlier expiry scheme) |
| `significations` | the registry; `lsearch`, `switch`, `uplevel` |
| `puts-sources`, `puts-destinations`, `puts-message` | `puts` |
| `exec-strict`, `exec-fond`, `exec-windows`, `motif-glob` | `exec` |
| `ensemble-simple` | `-simple` and `{--}` for ensembles |
| `marques-proc`, `marques-methodes` | marks declared by procedures, methods and lambdas |
| `liste-donnees` | lists hold data (bytecode included) |
| `deplacer`, `deplacer-mot` | `{|<}`, never on the command word |
| `lien`, `nom-annote` | `{&}`; a typed name keeps its type through variable lookup |

Tests: `exec.test` (exec-23.x), `parse.test` (parse-30.x), `dict.test` (dict-1.x),
`namespace.test` (namespace-58.x), and the prototype suite `tests_tclsh` (t173 to t198 for this
TIP). The core test suite passes except for the `httpProxy` tests, which fail without network
access in the test environment.

# Rejected Alternatives

* **Options with arguments** (`lsearch -kind regexp`): they change the arity and apply to
  every pattern at once.
* **Reading a meaning in the internal representation** (a word is a channel because it has
  the `channel` type): the cache falls at the first shimmer, and `puts $ch x` would no longer
  equal `puts [string trim $ch] x`. The annotation chooses the representation; it never
  reads a meaning from it.
* **Finding the destination call in the call tree** (a node number stamped on the head):
  one more implicit context in the interpreter, with exceptions for ensembles, aliases,
  coroutines, inline-compiled commands and TclOO. The delivery rule is a pure function of the
  value, which a compiler models easily.
* **A head on a head**, `{{<<}enc=utf-8}`: nested layers, and a collision when the core is a
  type (`{{int}a}` is already an anonymous product). The family form `{<<(enc=utf-8)}` is
  used; the old form is refused with a message that gives the new one.
* **`{K}`, `{=}`, `{"}FIN`**: a letter collides with type and note names; `{=}` is replaced by
  `[(...)]` (TIP 759); raw text is too much machinery.
* **`{@}` for the marks of a procedure** and **marks given by arity** (`proc name args heads
  body`): unreadable, and ambiguous for `method` and `apply`.
* **Rebinding a link by an untyped string**: a link that lost its type would silently write
  through instead (§ 9, TIP 2); a bare string shaped like a link is refused there.

# Open Issues

1. **Rection of C commands.** The prototype lists the rection of each core command in one
   table; `Tcl_SetCommandAnnotations` should replace it, and the detail per argument stay with
   the command, as for its options.
2. **Introspection.** The heads of a call in progress (`info frame`, `info level 0` with the
   adverb); the rection of a command; the source text of an annotated word in `info body` and
   `errorInfo` (show `{~}^a`, not only `^a`).
3. **Ensembles and adverbs.** The adverb belongs on the last word of the name, the one that
   names the verb (`dict "-default=$v"get $D k`); the ensemble relay does not pass it yet.
4. **Several adverbs** on one word (a list in the head, or parameters of one head:
   `{|(&,timeout=2000)}prog`).
5. **Signatures with options.** For a procedure with options, the marks are checked as a
   union, not per position; methods and lambdas check the keys and values of a variadic
   dict as a union too.
6. **`puts` copies** keep the final newline of `puts`; an abbreviated adverb (`{-no}`) is to
   be decided.
7. **Safe interpreters.** A policy per interpreter for the registry and for future
   first-word prefixes (`{^}set` would be `uplevel`).
8. **Cost.** The cost without heads is measured for the delivery test; it is to be measured
   again for the strictness check and future first-word prefixes.
9. **`{|<}` in `expr`**: not part of the expression grammar.
10. **Reserved for later TIPs.** `{#}` (comment word, TIP 401), `{:}` (structure labels),
    `{?}`, `{&&}`, `{||}` (conjunctions between commands), first-word prefixes (`{^}set`,
    `{::ns}cmd`, `{!}cmd` for strict name resolution, `{->}cmd`), guest languages
    (`{#!sql}`), a timeout for `exec` (`{-timeout=2000}exec`), per-call environment
    (`{|(env.NAME=value)}prog`), `{bytes}` for `puts`.

# Copyright

This document has been placed in the public domain.
