
The source code for Tcl is managed by fossil.  Tcl developers coordinate all
changes to the Tcl source code at

> [Tcl Source Code](https://core.tcl-lang.org/tcl/timeline)

Release Tcl 9.2a0 arises from the check-in with tag `core-9-2a0`.

Highlighted differences between Tcl 9.2 and Tcl 9.1 are summarized below,
with focus on changes important to programmers using the Tcl library and
writing Tcl scripts.

# Incompatibilities
 - regexp: [parentheses nested in a lookahead constraint no longer count as capturing](https://core.tcl-lang.org/tcl/tktview/5ea71f),
   so the following subexpressions are renumbered, and REs with a backref inside a lookahead constraint no longer compile.

# New commands and options
- New command [`grapheme`](https://core.tcl-lang.org/tips/doc/trunk/tip/756.md) for grapheme clusters.

# New public C API
-  New C API [`Tcl_GraphemeNext`](https://core.tcl-lang.org/tips/doc/trunk/tip/756.md) etc. for grapheme clusters.

# Bug fixes
 - [restrictions of lookahead constraints were not applied nested](https://core.tcl-lang.org/tcl/tktview/5ea71f)
 - [http/pkgIndex.tcl is missing some autoload entries](https://core.tcl-lang.org/tcl/tktview/923bf7)
 - [Why does FileCloseProc preserve standard descriptors during thread exit, but TcpCloseProc does not?](https://core.tcl-lang.org/tcl/tktview/f739b9)

# Updated bundled packages, libraries, standards, data
